/*
 * bsp-aa - Android Auto head unit for BSPlayer.
 *
 * Copyright (C) 2026 BSPlayer contributors
 * Based on openauto (Copyright (C) 2018 f1x.studio, Michal Szwaj) and its
 * opencardev fork: the Android Auto channel handling follows its services.
 *
 * This program is free software: you can redistribute it and/or modify it
 * under the terms of the GNU General Public License as published by the Free
 * Software Foundation, either version 3 of the License, or (at your option)
 * any later version. See COPYING in this directory.
 *
 * It uses aasdk (https://github.com/opencardev/aasdk) for the Android Auto
 * protocol: USB accessory mode, the TLS handshake and the channels. The
 * certificate it presents to the phone is the one aasdk ships.
 *
 * The player (tinymusic) starts this program and talks to it through pipes:
 *
 *   stdout (to the player), binary frames: type (1 byte), length (4 bytes,
 *   little endian), payload
 *     'S'  status text: "waiting", "connecting <phone>", "projecting <w> <h>",
 *          "ended", "error <message>"
 *     'V'  video: H.264 (Annex B) access unit, as the phone sends it
 *     'F'  "native": the phone asks to show the player's own screen
 *
 *   stdin (from the player), text lines:
 *     touch <action> <x> <y>   action 0 down, 1 up, 2 move; x/y in video pixels
 *     key <keycode> <0|1>      Android key code, released/pressed
 *     focus <native|projected> the player hides / shows Android Auto
 *     night <0|1>
 *
 *   The phone's sound (music, navigation voice, system sounds) is mixed here
 *   and played into an ALSA device (default "hw:Loopback,0,0", option -a);
 *   the player plays the other end of the loopback like a Bluetooth stream.
 */

#include <aasdk/Channel/Control/ControlServiceChannel.hpp>
#include <aasdk/Channel/Control/IControlServiceChannelEventHandler.hpp>
#include <aasdk/Channel/InputSource/InputSourceService.hpp>
#include <aasdk/Channel/MediaSink/Audio/Channel/GuidanceAudioChannel.hpp>
#include <aasdk/Channel/MediaSink/Audio/Channel/MediaAudioChannel.hpp>
#include <aasdk/Channel/MediaSink/Audio/Channel/SystemAudioChannel.hpp>
#include <aasdk/Channel/MediaSink/Audio/IAudioMediaSinkServiceEventHandler.hpp>
#include <aasdk/Channel/MediaSink/Video/Channel/VideoChannel.hpp>
#include <aasdk/Channel/MediaSink/Video/IVideoMediaSinkServiceEventHandler.hpp>
#include <aasdk/Channel/SensorSource/SensorSourceService.hpp>
#include <aasdk/Common/ModernLogger.hpp>
#include <aasdk/Messenger/Cryptor.hpp>
#include <aasdk/Messenger/MessageInStream.hpp>
#include <aasdk/Messenger/MessageOutStream.hpp>
#include <aasdk/Messenger/Messenger.hpp>
#include <aasdk/Transport/SSLWrapper.hpp>
#include <aasdk/Transport/USBTransport.hpp>
#include <aasdk/USB/AOAPDevice.hpp>
#include <aasdk/USB/AccessoryModeQueryChainFactory.hpp>
#include <aasdk/USB/AccessoryModeQueryFactory.hpp>
#include <aasdk/USB/ConnectedAccessoriesEnumerator.hpp>
#include <aasdk/USB/USBHub.hpp>
#include <aasdk/USB/USBWrapper.hpp>
#include <aap_protobuf/service/control/message/AudioFocusRequestType.pb.h>
#include <aap_protobuf/service/control/message/AudioFocusStateType.pb.h>
#include <aap_protobuf/service/control/message/NavFocusType.pb.h>
#include <aap_protobuf/service/media/sink/message/KeyCode.pb.h>
#include <aap_protobuf/service/sensorsource/message/DrivingStatus.pb.h>
#include <aap_protobuf/service/sensorsource/message/SensorType.pb.h>

#include <alsa/asoundlib.h>
#include <boost/asio.hpp>
#include <libusb.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <csignal>
#include <unistd.h>

namespace ctl = aap_protobuf::service::control::message;
namespace media = aap_protobuf::service::media;
namespace sensor = aap_protobuf::service::sensorsource::message;
namespace input = aap_protobuf::service::inputsource::message;
using aasdk::channel::SendPromise;

/* ------------------------------------------------------------------ */
/* settings (command line)                                             */
/* ------------------------------------------------------------------ */

static struct {
    int width = 800, height = 480; /* video the phone sends: 800x480, 1280x720 or 1920x1080 */
    int dpi = 140;
    bool full_hd = false; /* -s WxHx: offer 1920x1080 on 1080p screens */
    std::string alsa = "hw:Loopback,0,0";
    std::string name = "BSPlayer";
} cfg;

/* ------------------------------------------------------------------ */
/* log (stderr: the player keeps it in /tmp/log/bsp-aa.log)            */
/* ------------------------------------------------------------------ */

static void log_msg(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void log_msg(const char *fmt, ...)
{
    auto now = std::chrono::steady_clock::now().time_since_epoch();
    double t = std::chrono::duration<double>(now).count();
    va_list ap;
    va_start(ap, fmt);
    char buf[1024];
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    fprintf(stderr, "[%10.3f] %s\n", t, buf);
    fflush(stderr);
}

/* ------------------------------------------------------------------ */
/* frames to the player                                                */
/* ------------------------------------------------------------------ */

static std::mutex out_lock;
static FILE *proto_out = stdout; /* private copy of the original stdout, see main() */

static void send_frame(char type, const void *data, size_t len)
{
    std::lock_guard<std::mutex> g(out_lock);
    unsigned char hdr[5] = { (unsigned char)type, (unsigned char)(len & 0xff), (unsigned char)((len >> 8) & 0xff),
                             (unsigned char)((len >> 16) & 0xff), (unsigned char)((len >> 24) & 0xff) };
    if (fwrite(hdr, 1, 5, proto_out) != 5 || (len && fwrite(data, 1, len, proto_out) != len) ||
        fflush(proto_out) != 0) {
        log_msg("player pipe closed: exiting");
        _exit(0);
    }
}

static void send_status(const std::string &s)
{
    log_msg("status: %s", s.c_str());
    send_frame('S', s.data(), s.size());
}

/* ------------------------------------------------------------------ */
/* sound: three streams from the phone mixed into one ALSA output     */
/* ------------------------------------------------------------------ */

class Mixer {
  public:
    enum { MEDIA, GUIDANCE, SYSTEM, NSTREAM };

    void start()
    {
        thr_ = std::thread([this] { run(); });
    }

    /* PCM S16 from the phone: media is 48 kHz stereo, the others 16 kHz mono */
    void write(int stream, const uint8_t *data, size_t len)
    {
        const int16_t *s = reinterpret_cast<const int16_t *>(data);
        size_t n = len / 2;
        std::lock_guard<std::mutex> g(lk_);
        auto &q = q_[stream];
        if (stream == MEDIA) {
            q.insert(q.end(), s, s + n);
        } else { /* 16 kHz mono -> 48 kHz stereo (linear interpolation) */
            for (size_t i = 0; i < n; i++) {
                int a = last_[stream], b = s[i];
                for (int k = 1; k <= 3; k++) {
                    int16_t v = (int16_t)(a + (b - a) * k / 3);
                    q.push_back(v);
                    q.push_back(v);
                }
                last_[stream] = (int16_t)b;
            }
        }
        size_t cap = 48000 * 2; /* at most 1 s queued: drop the oldest */
        if (q.size() > cap)
            q.erase(q.begin(), q.begin() + (long)(q.size() - cap));
        cv_.notify_one();
    }

    void reset(int stream)
    {
        std::lock_guard<std::mutex> g(lk_);
        q_[stream].clear();
        last_[stream] = 0;
    }

  private:
    void run()
    {
        const int frames = 960; /* 20 ms */
        std::vector<int16_t> buf(frames * 2);
        snd_pcm_t *pcm = nullptr;
        for (;;) {
            if (!pcm) {
                int r = snd_pcm_open(&pcm, cfg.alsa.c_str(), SND_PCM_STREAM_PLAYBACK, 0);
                if (r == 0)
                    r = snd_pcm_set_params(pcm, SND_PCM_FORMAT_S16_LE, SND_PCM_ACCESS_RW_INTERLEAVED, 2, 48000, 1,
                                           60000);
                if (r < 0) {
                    log_msg("sound: cannot open %s: %s (retrying)", cfg.alsa.c_str(), snd_strerror(r));
                    if (pcm)
                        snd_pcm_close(pcm);
                    pcm = nullptr;
                    std::this_thread::sleep_for(std::chrono::seconds(5));
                    continue;
                }
                log_msg("sound: playing into %s", cfg.alsa.c_str());
            }
            {
                /* mix what is there; silence keeps the loopback running */
                std::unique_lock<std::mutex> g(lk_);
                std::fill(buf.begin(), buf.end(), 0);
                for (int s = 0; s < NSTREAM; s++) {
                    auto &q = q_[s];
                    size_t n = std::min(q.size(), buf.size());
                    for (size_t i = 0; i < n; i++) {
                        int v = buf[i] + q[i];
                        buf[i] = (int16_t)std::max(-32768, std::min(32767, v));
                    }
                    q.erase(q.begin(), q.begin() + (long)n);
                }
            }
            snd_pcm_sframes_t w = snd_pcm_writei(pcm, buf.data(), frames);
            if (w < 0) {
                w = snd_pcm_recover(pcm, (int)w, 1);
                if (w < 0) {
                    log_msg("sound: write failed: %s", snd_strerror((int)w));
                    snd_pcm_close(pcm);
                    pcm = nullptr;
                }
            }
        }
    }

    std::thread thr_;
    std::mutex lk_;
    std::condition_variable cv_;
    std::deque<int16_t> q_[NSTREAM];
    int16_t last_[NSTREAM] = {};
};

static Mixer mixer;

/* ------------------------------------------------------------------ */
/* the services (channels) the head unit offers                        */
/* ------------------------------------------------------------------ */

class Service {
  public:
    typedef std::shared_ptr<Service> Pointer;
    virtual ~Service() = default;
    virtual void start() = 0;
    virtual void stop() = 0;
    virtual void fillFeatures(ctl::ServiceDiscoveryResponse &response) = 0;
};

static void ignore_ok() {}

static media::sink::message::VideoCodecResolutionType video_res()
{
    if (cfg.height >= 1080)
        return media::sink::message::VIDEO_1920x1080;
    if (cfg.height >= 720)
        return media::sink::message::VIDEO_1280x720;
    return media::sink::message::VIDEO_800x480;
}

/* ---- video ---- */

class VideoService : public Service,
                     public aasdk::channel::mediasink::video::IVideoMediaSinkServiceEventHandler,
                     public std::enable_shared_from_this<VideoService> {
  public:
    VideoService(boost::asio::io_service &io, aasdk::messenger::IMessenger::Pointer m)
        : strand_(io), channel_(std::make_shared<aasdk::channel::mediasink::video::channel::VideoChannel>(strand_, m))
    {
    }

    void start() override
    {
        strand_.dispatch([this, self = shared_from_this()]() { channel_->receive(self); });
    }
    void stop() override {}

    void fillFeatures(ctl::ServiceDiscoveryResponse &response) override
    {
        auto *svc = response.add_channels();
        svc->set_id(static_cast<uint32_t>(channel_->getId()));
        auto *v = svc->mutable_media_sink_service();
        v->set_available_type(media::shared::message::MEDIA_CODEC_VIDEO_H264_BP);
        v->set_available_while_in_call(true);
        auto *c = v->add_video_configs();
        c->set_codec_resolution(video_res());
        c->set_frame_rate(media::sink::message::VIDEO_FPS_30);
        c->set_height_margin(0);
        c->set_width_margin(0);
        c->set_density(cfg.dpi);
    }

    void onChannelOpenRequest(const ctl::ChannelOpenRequest &) override
    {
        ctl::ChannelOpenResponse r;
        r.set_status(aap_protobuf::shared::STATUS_SUCCESS);
        auto p = SendPromise::defer(strand_);
        p->then(ignore_ok, [this, self = shared_from_this()](auto e) { onChannelError(e); });
        channel_->sendChannelOpenResponse(r, std::move(p));
        channel_->receive(shared_from_this());
    }

    void onMediaChannelSetupRequest(const media::shared::message::Setup &) override
    {
        media::shared::message::Config r;
        r.set_status(media::shared::message::Config::STATUS_READY);
        r.set_max_unacked(1);
        r.add_configuration_indices(0);
        auto p = SendPromise::defer(strand_);
        p->then([this, self = shared_from_this()]() { sendFocus(); },
                [this, self = shared_from_this()](auto e) { onChannelError(e); });
        channel_->sendChannelSetupResponse(r, std::move(p));
        channel_->receive(shared_from_this());
    }

    void onMediaChannelStartIndication(const media::shared::message::Start &ind) override
    {
        session_ = ind.session_id();
        send_status("projecting " + std::to_string(cfg.width) + " " + std::to_string(cfg.height));
        channel_->receive(shared_from_this());
    }

    void onMediaChannelStopIndication(const media::shared::message::Stop &) override
    {
        channel_->receive(shared_from_this());
    }

    void onMediaWithTimestampIndication(aasdk::messenger::Timestamp::ValueType,
                                        const aasdk::common::DataConstBuffer &buf) override
    {
        send_frame('V', buf.cdata, buf.size);
        media::source::message::Ack ack;
        ack.set_session_id(session_);
        ack.set_ack(1);
        auto p = SendPromise::defer(strand_);
        p->then(ignore_ok, [this, self = shared_from_this()](auto e) { onChannelError(e); });
        channel_->sendMediaAckIndication(ack, std::move(p));
        channel_->receive(shared_from_this());
    }

    void onMediaIndication(const aasdk::common::DataConstBuffer &buf) override
    {
        onMediaWithTimestampIndication(0, buf);
    }

    void onVideoFocusRequest(const media::video::message::VideoFocusRequestNotification &req) override
    {
        if (req.mode() == media::video::message::VIDEO_FOCUS_NATIVE) {
            log_msg("video: the phone asks for the player's own screen");
            send_frame('F', "native", 6);
        }
        sendFocus();
        channel_->receive(shared_from_this());
    }

    /* the player shows (projected) or hides (native) Android Auto */
    void setFocus(bool projected)
    {
        strand_.dispatch([this, self = shared_from_this(), projected]() {
            projected_ = projected;
            sendFocus(true);
        });
    }

    void onChannelError(const aasdk::error::Error &e) override
    {
        if (e.getCode() != aasdk::error::ErrorCode::OPERATION_ABORTED)
            log_msg("video channel: %s", e.what());
    }

  private:
    void sendFocus(bool unsolicited = false)
    {
        media::video::message::VideoFocusNotification n;
        n.set_focus(projected_ ? media::video::message::VIDEO_FOCUS_PROJECTED
                               : media::video::message::VIDEO_FOCUS_NATIVE);
        n.set_unsolicited(unsolicited);
        auto p = SendPromise::defer(strand_);
        p->then(ignore_ok, [this, self = shared_from_this()](auto e) { onChannelError(e); });
        channel_->sendVideoFocusIndication(n, std::move(p));
    }

    boost::asio::io_service::strand strand_;
    std::shared_ptr<aasdk::channel::mediasink::video::channel::VideoChannel> channel_;
    int32_t session_ = -1;
    bool projected_ = true;
};

/* ---- sound ---- */

template <class Channel>
class AudioService : public Service,
                     public aasdk::channel::mediasink::audio::IAudioMediaSinkServiceEventHandler,
                     public std::enable_shared_from_this<AudioService<Channel>> {
  public:
    AudioService(boost::asio::io_service &io, aasdk::messenger::IMessenger::Pointer m, int stream)
        : strand_(io), channel_(std::make_shared<Channel>(strand_, m)), stream_(stream)
    {
    }

    void start() override
    {
        strand_.dispatch([this, self = this->shared_from_this()]() { channel_->receive(self); });
    }
    void stop() override
    {
        mixer.reset(stream_);
    }

    void fillFeatures(ctl::ServiceDiscoveryResponse &response) override
    {
        auto *svc = response.add_channels();
        svc->set_id(static_cast<uint32_t>(channel_->getId()));
        auto *a = svc->mutable_media_sink_service();
        a->set_available_type(media::shared::message::MEDIA_CODEC_AUDIO_PCM);
        a->set_audio_type(stream_ == Mixer::MEDIA      ? media::sink::message::AUDIO_STREAM_MEDIA
                          : stream_ == Mixer::GUIDANCE ? media::sink::message::AUDIO_STREAM_GUIDANCE
                                                       : media::sink::message::AUDIO_STREAM_SYSTEM_AUDIO);
        a->set_available_while_in_call(true);
        auto *c = a->add_audio_configs();
        c->set_sampling_rate(stream_ == Mixer::MEDIA ? 48000 : 16000);
        c->set_number_of_bits(16);
        c->set_number_of_channels(stream_ == Mixer::MEDIA ? 2 : 1);
    }

    void onChannelOpenRequest(const ctl::ChannelOpenRequest &) override
    {
        ctl::ChannelOpenResponse r;
        r.set_status(aap_protobuf::shared::STATUS_SUCCESS);
        auto p = SendPromise::defer(strand_);
        p->then(ignore_ok, [this, self = this->shared_from_this()](auto e) { onChannelError(e); });
        channel_->sendChannelOpenResponse(r, std::move(p));
        channel_->receive(this->shared_from_this());
    }

    void onMediaChannelSetupRequest(const media::shared::message::Setup &) override
    {
        media::shared::message::Config r;
        r.set_status(media::shared::message::Config::STATUS_READY);
        r.set_max_unacked(1);
        r.add_configuration_indices(0);
        auto p = SendPromise::defer(strand_);
        p->then(ignore_ok, [this, self = this->shared_from_this()](auto e) { onChannelError(e); });
        channel_->sendChannelSetupResponse(r, std::move(p));
        channel_->receive(this->shared_from_this());
    }

    void onMediaChannelStartIndication(const media::shared::message::Start &ind) override
    {
        session_ = ind.session_id();
        channel_->receive(this->shared_from_this());
    }

    void onMediaChannelStopIndication(const media::shared::message::Stop &) override
    {
        session_ = -1;
        mixer.reset(stream_);
        channel_->receive(this->shared_from_this());
    }

    void onMediaWithTimestampIndication(aasdk::messenger::Timestamp::ValueType,
                                        const aasdk::common::DataConstBuffer &buf) override
    {
        mixer.write(stream_, buf.cdata, buf.size);
        media::source::message::Ack ack;
        ack.set_session_id(session_);
        ack.set_ack(1);
        auto p = SendPromise::defer(strand_);
        p->then(ignore_ok, [this, self = this->shared_from_this()](auto e) { onChannelError(e); });
        channel_->sendMediaAckIndication(ack, std::move(p));
        channel_->receive(this->shared_from_this());
    }

    void onMediaIndication(const aasdk::common::DataConstBuffer &buf) override
    {
        onMediaWithTimestampIndication(0, buf);
    }

    void onChannelError(const aasdk::error::Error &e) override
    {
        if (e.getCode() != aasdk::error::ErrorCode::OPERATION_ABORTED)
            log_msg("sound channel %d: %s", stream_, e.what());
    }

  private:
    boost::asio::io_service::strand strand_;
    std::shared_ptr<Channel> channel_;
    int stream_;
    int32_t session_ = -1;
};

/* ---- touch and keys ---- */

class InputService : public Service,
                     public aasdk::channel::inputsource::IInputSourceServiceEventHandler,
                     public std::enable_shared_from_this<InputService> {
  public:
    InputService(boost::asio::io_service &io, aasdk::messenger::IMessenger::Pointer m)
        : strand_(io), channel_(std::make_shared<aasdk::channel::inputsource::InputSourceService>(strand_, m))
    {
    }

    void start() override
    {
        strand_.dispatch([this, self = shared_from_this()]() { channel_->receive(self); });
    }
    void stop() override {}

    void fillFeatures(ctl::ServiceDiscoveryResponse &response) override
    {
        auto *svc = response.add_channels();
        svc->set_id(static_cast<uint32_t>(channel_->getId()));
        auto *in = svc->mutable_input_source_service();
        for (int k : keys())
            in->add_keycodes_supported(k);
        auto *ts = in->add_touchscreen();
        ts->set_width(cfg.width);
        ts->set_height(cfg.height);
    }

    void onChannelOpenRequest(const ctl::ChannelOpenRequest &) override
    {
        ctl::ChannelOpenResponse r;
        r.set_status(aap_protobuf::shared::STATUS_SUCCESS);
        auto p = SendPromise::defer(strand_);
        p->then(ignore_ok, [this, self = shared_from_this()](auto e) { onChannelError(e); });
        channel_->sendChannelOpenResponse(r, std::move(p));
        channel_->receive(shared_from_this());
    }

    void onKeyBindingRequest(const media::sink::message::KeyBindingRequest &) override
    {
        media::sink::message::KeyBindingResponse r;
        r.set_status(aap_protobuf::shared::STATUS_SUCCESS);
        auto p = SendPromise::defer(strand_);
        p->then(ignore_ok, [this, self = shared_from_this()](auto e) { onChannelError(e); });
        channel_->sendKeyBindingResponse(r, std::move(p));
        channel_->receive(shared_from_this());
    }

    void onChannelError(const aasdk::error::Error &e) override
    {
        if (e.getCode() != aasdk::error::ErrorCode::OPERATION_ABORTED)
            log_msg("input channel: %s", e.what());
    }

    void touch(int action, int x, int y)
    {
        strand_.dispatch([this, self = shared_from_this(), action, x, y]() {
            input::InputReport r;
            r.set_timestamp(now_us());
            auto *t = r.mutable_touch_event();
            t->set_action(action == 0   ? input::ACTION_DOWN
                          : action == 1 ? input::ACTION_UP
                                        : input::ACTION_MOVED);
            t->set_action_index(0);
            auto *pt = t->add_pointer_data();
            pt->set_x((uint32_t)std::max(0, std::min(cfg.width - 1, x)));
            pt->set_y((uint32_t)std::max(0, std::min(cfg.height - 1, y)));
            pt->set_pointer_id(0);
            send(r);
        });
    }

    void key(int code, bool down)
    {
        strand_.dispatch([this, self = shared_from_this(), code, down]() {
            input::InputReport r;
            r.set_timestamp(now_us());
            auto *k = r.mutable_key_event()->add_keys();
            k->set_keycode((uint32_t)code);
            k->set_down(down);
            k->set_metastate(0);
            k->set_longpress(false);
            send(r);
        });
    }

  private:
    static std::vector<int> keys()
    {
        using namespace media::sink::message;
        return { KEYCODE_HOME, KEYCODE_BACK, KEYCODE_DPAD_CENTER, KEYCODE_SEARCH, KEYCODE_MEDIA_PLAY_PAUSE,
                 KEYCODE_MEDIA_NEXT, KEYCODE_MEDIA_PREVIOUS };
    }
    static uint64_t now_us()
    {
        return (uint64_t)std::chrono::duration_cast<std::chrono::microseconds>(
                   std::chrono::steady_clock::now().time_since_epoch())
            .count();
    }
    void send(const input::InputReport &r)
    {
        auto p = SendPromise::defer(strand_);
        p->then(ignore_ok, [this, self = shared_from_this()](auto e) { onChannelError(e); });
        channel_->sendInputReport(r, std::move(p));
    }

    boost::asio::io_service::strand strand_;
    std::shared_ptr<aasdk::channel::inputsource::InputSourceService> channel_;
};

/* ---- sensors: driving status (unrestricted) and night mode. The phone
 *      uses its own GPS for navigation. ---- */

class SensorService : public Service,
                      public aasdk::channel::sensorsource::ISensorSourceServiceEventHandler,
                      public std::enable_shared_from_this<SensorService> {
  public:
    SensorService(boost::asio::io_service &io, aasdk::messenger::IMessenger::Pointer m)
        : strand_(io), channel_(std::make_shared<aasdk::channel::sensorsource::SensorSourceService>(strand_, m))
    {
    }

    void start() override
    {
        strand_.dispatch([this, self = shared_from_this()]() { channel_->receive(self); });
    }
    void stop() override {}

    void fillFeatures(ctl::ServiceDiscoveryResponse &response) override
    {
        auto *svc = response.add_channels();
        svc->set_id(static_cast<uint32_t>(channel_->getId()));
        auto *s = svc->mutable_sensor_source_service();
        s->add_sensors()->set_sensor_type(sensor::SENSOR_DRIVING_STATUS_DATA);
        s->add_sensors()->set_sensor_type(sensor::SENSOR_NIGHT_MODE);
    }

    void onChannelOpenRequest(const ctl::ChannelOpenRequest &) override
    {
        ctl::ChannelOpenResponse r;
        r.set_status(aap_protobuf::shared::STATUS_SUCCESS);
        auto p = SendPromise::defer(strand_);
        p->then(ignore_ok, [this, self = shared_from_this()](auto e) { onChannelError(e); });
        channel_->sendChannelOpenResponse(r, std::move(p));
        channel_->receive(shared_from_this());
    }

    void onSensorStartRequest(const sensor::SensorRequest &req) override
    {
        sensor::SensorStartResponseMessage r;
        r.set_status(aap_protobuf::shared::STATUS_SUCCESS);
        auto p = SendPromise::defer(strand_);
        auto type = req.type();
        p->then(
            [this, self = shared_from_this(), type]() {
                if (type == sensor::SENSOR_DRIVING_STATUS_DATA)
                    sendDriving();
                else if (type == sensor::SENSOR_NIGHT_MODE)
                    sendNight();
            },
            [this, self = shared_from_this()](auto e) { onChannelError(e); });
        channel_->sendSensorStartResponse(r, std::move(p));
        channel_->receive(shared_from_this());
    }

    void setNight(bool night)
    {
        strand_.dispatch([this, self = shared_from_this(), night]() {
            if (night_ != night) {
                night_ = night;
                sendNight();
            }
        });
    }

    void onChannelError(const aasdk::error::Error &e) override
    {
        if (e.getCode() != aasdk::error::ErrorCode::OPERATION_ABORTED)
            log_msg("sensor channel: %s", e.what());
    }

  private:
    void sendDriving()
    {
        sensor::SensorBatch b;
        b.add_driving_status_data()->set_status(sensor::DRIVE_STATUS_UNRESTRICTED);
        send(b);
    }
    void sendNight()
    {
        sensor::SensorBatch b;
        b.add_night_mode_data()->set_night_mode(night_);
        send(b);
    }
    void send(const sensor::SensorBatch &b)
    {
        auto p = SendPromise::defer(strand_);
        p->then(ignore_ok, [this, self = shared_from_this()](auto e) { onChannelError(e); });
        channel_->sendSensorEventIndication(b, std::move(p));
    }

    boost::asio::io_service::strand strand_;
    std::shared_ptr<aasdk::channel::sensorsource::SensorSourceService> channel_;
    bool night_ = false;
};

/* ------------------------------------------------------------------ */
/* one connection to a phone                                           */
/* ------------------------------------------------------------------ */

class Session : public aasdk::channel::control::IControlServiceChannelEventHandler,
                public std::enable_shared_from_this<Session> {
  public:
    typedef std::shared_ptr<Session> Pointer;

    Session(boost::asio::io_service &io, aasdk::transport::ITransport::Pointer transport,
            std::function<void()> onQuit)
        : io_(io), strand_(io), timer_(io), transport_(std::move(transport)), onQuit_(std::move(onQuit))
    {
        cryptor_ = std::make_shared<aasdk::messenger::Cryptor>(std::make_shared<aasdk::transport::SSLWrapper>());
        cryptor_->init();
        messenger_ = std::make_shared<aasdk::messenger::Messenger>(
            io, std::make_shared<aasdk::messenger::MessageInStream>(io, transport_, cryptor_),
            std::make_shared<aasdk::messenger::MessageOutStream>(io, transport_, cryptor_));
        control_ = std::make_shared<aasdk::channel::control::ControlServiceChannel>(strand_, messenger_);

        video = std::make_shared<VideoService>(io, messenger_);
        inputs = std::make_shared<InputService>(io, messenger_);
        sensors = std::make_shared<SensorService>(io, messenger_);
        services_ = {
            video,
            std::make_shared<AudioService<aasdk::channel::mediasink::audio::channel::MediaAudioChannel>>(
                io, messenger_, Mixer::MEDIA),
            std::make_shared<AudioService<aasdk::channel::mediasink::audio::channel::GuidanceAudioChannel>>(
                io, messenger_, Mixer::GUIDANCE),
            std::make_shared<AudioService<aasdk::channel::mediasink::audio::channel::SystemAudioChannel>>(
                io, messenger_, Mixer::SYSTEM),
            inputs,
            sensors,
        };
    }

    void start()
    {
        strand_.dispatch([this, self = shared_from_this()]() {
            for (auto &s : services_)
                s->start();
            auto p = SendPromise::defer(strand_);
            p->then(ignore_ok, [this, self = shared_from_this()](auto e) { onChannelError(e); });
            control_->sendVersionRequest(std::move(p));
            control_->receive(shared_from_this());
        });
    }

    void stop()
    {
        stopping_ = true;
        strand_.dispatch([this, self = shared_from_this()]() {
            boost::system::error_code ec;
            timer_.cancel(ec);
            for (auto &s : services_)
                s->stop();
            try {
                messenger_->stop();
                transport_->stop();
                cryptor_->deinit();
            } catch (...) {
            }
        });
    }

    /* ---- control channel ---- */

    void onVersionResponse(uint16_t major, uint16_t minor, aap_protobuf::shared::MessageStatus status) override
    {
        log_msg("phone protocol version %u.%u", major, minor);
        if (status == aap_protobuf::shared::STATUS_NO_COMPATIBLE_VERSION) {
            send_status("error the phone's Android Auto version is not supported");
            quit();
            return;
        }
        try {
            cryptor_->doHandshake();
            auto p = SendPromise::defer(strand_);
            p->then(ignore_ok, [this, self = shared_from_this()](auto e) { onChannelError(e); });
            control_->sendHandshake(cryptor_->readHandshakeBuffer(), std::move(p));
            control_->receive(shared_from_this());
        } catch (const aasdk::error::Error &e) {
            onChannelError(e);
        }
    }

    void onHandshake(const aasdk::common::DataConstBuffer &payload) override
    {
        try {
            cryptor_->writeHandshakeBuffer(payload);
            if (!cryptor_->doHandshake()) {
                auto p = SendPromise::defer(strand_);
                p->then(ignore_ok, [this, self = shared_from_this()](auto e) { onChannelError(e); });
                control_->sendHandshake(cryptor_->readHandshakeBuffer(), std::move(p));
            } else {
                log_msg("secure connection established");
                ctl::AuthResponse r;
                r.set_status(aap_protobuf::shared::STATUS_SUCCESS);
                auto p = SendPromise::defer(strand_);
                p->then(ignore_ok, [this, self = shared_from_this()](auto e) { onChannelError(e); });
                control_->sendAuthComplete(r, std::move(p));
            }
            control_->receive(shared_from_this());
        } catch (const aasdk::error::Error &e) {
            onChannelError(e);
        }
    }

    void onServiceDiscoveryRequest(const ctl::ServiceDiscoveryRequest &req) override
    {
        log_msg("phone: %s (%s)", req.device_name().c_str(), req.label_text().c_str());
        send_status("connecting " + req.device_name());
        ctl::ServiceDiscoveryResponse r;
        r.mutable_channels()->Reserve(16);
        r.set_driver_position(ctl::DRIVER_POSITION_LEFT);
        r.set_display_name(cfg.name);
        r.set_probe_for_support(false);
        auto *ping = r.mutable_connection_configuration()->mutable_ping_configuration();
        ping->set_tracked_ping_count(5);
        ping->set_timeout_ms(3000);
        ping->set_interval_ms(1000);
        ping->set_high_latency_threshold_ms(200);
        auto *hu = r.mutable_headunit_info();
        hu->set_make("BSPlayer");
        hu->set_model("BSPlayer");
        hu->set_year("2026");
        hu->set_vehicle_id("bsplayer");
        hu->set_head_unit_make("BSPlayer");
        hu->set_head_unit_model("BSPlayer");
        hu->set_head_unit_software_build("1");
        hu->set_head_unit_software_version(BSP_AA_VERSION);
        for (auto &s : services_)
            s->fillFeatures(r);
        auto p = SendPromise::defer(strand_);
        p->then([this, self = shared_from_this()]() { schedulePing(); },
                [this, self = shared_from_this()](auto e) { onChannelError(e); });
        control_->sendServiceDiscoveryResponse(r, std::move(p));
        control_->receive(shared_from_this());
    }

    void onAudioFocusRequest(const ctl::AudioFocusRequest &req) override
    {
        ctl::AudioFocusNotification r;
        r.set_focus_state(req.audio_focus_type() == ctl::AUDIO_FOCUS_RELEASE ? ctl::AUDIO_FOCUS_STATE_LOSS
                                                                             : ctl::AUDIO_FOCUS_STATE_GAIN);
        auto p = SendPromise::defer(strand_);
        p->then(ignore_ok, [this, self = shared_from_this()](auto e) { onChannelError(e); });
        control_->sendAudioFocusResponse(r, std::move(p));
        control_->receive(shared_from_this());
    }

    void onByeByeRequest(const ctl::ByeByeRequest &req) override
    {
        log_msg("phone ends the session (reason %d)", (int)req.reason());
        ctl::ByeByeResponse r;
        auto p = SendPromise::defer(strand_);
        p->then([this, self = shared_from_this()]() { quit(); },
                [this, self = shared_from_this()](auto e) { onChannelError(e); });
        control_->sendShutdownResponse(r, std::move(p));
    }

    void onByeByeResponse(const ctl::ByeByeResponse &) override
    {
        quit();
    }

    void onBatteryStatusNotification(const ctl::BatteryStatusNotification &) override
    {
        control_->receive(shared_from_this());
    }

    void onNavigationFocusRequest(const ctl::NavFocusRequestNotification &) override
    {
        ctl::NavFocusNotification r;
        r.set_focus_type(ctl::NAV_FOCUS_PROJECTED);
        auto p = SendPromise::defer(strand_);
        p->then(ignore_ok, [this, self = shared_from_this()](auto e) { onChannelError(e); });
        control_->sendNavigationFocusResponse(r, std::move(p));
        control_->receive(shared_from_this());
    }

    void onVoiceSessionRequest(const ctl::VoiceSessionNotification &) override
    {
        control_->receive(shared_from_this());
    }

    void onPingRequest(const ctl::PingRequest &req) override
    {
        ctl::PingResponse r;
        r.set_timestamp(req.timestamp());
        auto p = SendPromise::defer(strand_);
        p->then(ignore_ok, [this, self = shared_from_this()](auto e) { onChannelError(e); });
        control_->sendPingResponse(r, std::move(p));
        control_->receive(shared_from_this());
    }

    void onPingResponse(const ctl::PingResponse &) override
    {
        pongs_++;
        control_->receive(shared_from_this());
    }

    void onChannelError(const aasdk::error::Error &e) override
    {
        if (e.getCode() == aasdk::error::ErrorCode::OPERATION_ABORTED || stopping_)
            return;
        log_msg("connection error: %s", e.what());
        quit();
    }

    std::shared_ptr<VideoService> video;
    std::shared_ptr<InputService> inputs;
    std::shared_ptr<SensorService> sensors;

  private:
    void schedulePing()
    {
        timer_.expires_from_now(boost::posix_time::seconds(2));
        timer_.async_wait(strand_.wrap([this, self = shared_from_this()](const boost::system::error_code &ec) {
            if (ec || stopping_)
                return;
            if (pings_ - pongs_ > 4) {
                log_msg("the phone stopped answering");
                quit();
                return;
            }
            ctl::PingRequest r;
            r.set_timestamp((int64_t)std::chrono::duration_cast<std::chrono::microseconds>(
                                std::chrono::steady_clock::now().time_since_epoch())
                                .count());
            pings_++;
            auto p = SendPromise::defer(strand_);
            p->then(ignore_ok, [this, self = shared_from_this()](auto e) { onChannelError(e); });
            control_->sendPingRequest(r, std::move(p));
            schedulePing();
        }));
    }

    void quit()
    {
        if (quitting_.exchange(true))
            return;
        io_.post(onQuit_);
    }

    boost::asio::io_service &io_;
    boost::asio::io_service::strand strand_;
    boost::asio::deadline_timer timer_;
    aasdk::transport::ITransport::Pointer transport_;
    aasdk::messenger::ICryptor::Pointer cryptor_;
    aasdk::messenger::IMessenger::Pointer messenger_;
    std::shared_ptr<aasdk::channel::control::ControlServiceChannel> control_;
    std::vector<Service::Pointer> services_;
    std::function<void()> onQuit_;
    std::atomic<bool> stopping_{ false }, quitting_{ false };
    int pings_ = 0, pongs_ = 0;
};

/* ------------------------------------------------------------------ */
/* waiting for phones on USB                                           */
/* ------------------------------------------------------------------ */

class App : public std::enable_shared_from_this<App> {
  public:
    App(boost::asio::io_service &io, libusb_context *usb)
        : io_(io), strand_(io), usbWrapper_(usb), queryFactory_(usbWrapper_, io),
          queryChainFactory_(usbWrapper_, io, queryFactory_)
    {
    }

    void wait()
    {
        strand_.dispatch([this, self = shared_from_this()]() {
            send_status("waiting");
            hub_ = std::make_shared<aasdk::usb::USBHub>(usbWrapper_, io_, queryChainFactory_);
            auto p = aasdk::usb::IUSBHub::Promise::defer(strand_);
            p->then([this, self = shared_from_this()](aasdk::usb::DeviceHandle h) { onDevice(h); },
                    [this, self = shared_from_this()](const aasdk::error::Error &e) {
                        if (e.getCode() != aasdk::error::ErrorCode::OPERATION_ABORTED)
                            log_msg("USB: %s", e.what());
                    });
            hub_->start(std::move(p));
            /* phones already plugged in */
            enumerator_ = std::make_shared<aasdk::usb::ConnectedAccessoriesEnumerator>(usbWrapper_, io_,
                                                                                       queryChainFactory_);
            auto e = aasdk::usb::IConnectedAccessoriesEnumerator::Promise::defer(strand_);
            e->then([](bool found) { log_msg("USB scan: %s", found ? "a phone switched to Android Auto" : "none"); },
                    [](const aasdk::error::Error &err) { log_msg("USB scan: %s", err.what()); });
            enumerator_->enumerate(std::move(e));
        });
    }

    std::shared_ptr<Session> session()
    {
        std::lock_guard<std::mutex> g(lk_);
        return session_;
    }

  private:
    void onDevice(aasdk::usb::DeviceHandle h)
    {
        log_msg("phone connected in Android Auto mode");
        if (enumerator_)
            enumerator_->cancel();
        try {
            auto dev = aasdk::usb::AOAPDevice::create(usbWrapper_, io_, h);
            auto transport = std::make_shared<aasdk::transport::USBTransport>(io_, std::move(dev));
            auto s = std::make_shared<Session>(io_, std::move(transport),
                                               [this, self = shared_from_this()]() { onQuit(); });
            {
                std::lock_guard<std::mutex> g(lk_);
                session_ = s;
            }
            s->start();
        } catch (const aasdk::error::Error &e) {
            log_msg("cannot start Android Auto: %s", e.what());
            send_status(std::string("error ") + e.what());
            wait();
        }
    }

    void onQuit()
    {
        strand_.dispatch([this, self = shared_from_this()]() {
            std::shared_ptr<Session> s;
            {
                std::lock_guard<std::mutex> g(lk_);
                s.swap(session_);
            }
            if (s)
                s->stop();
            send_status("ended");
            wait();
        });
    }

    boost::asio::io_service &io_;
    boost::asio::io_service::strand strand_;
    aasdk::usb::USBWrapper usbWrapper_;
    aasdk::usb::AccessoryModeQueryFactory queryFactory_;
    aasdk::usb::AccessoryModeQueryChainFactory queryChainFactory_;
    std::shared_ptr<aasdk::usb::USBHub> hub_;
    std::shared_ptr<aasdk::usb::ConnectedAccessoriesEnumerator> enumerator_;
    std::mutex lk_;
    std::shared_ptr<Session> session_;
};

/* ------------------------------------------------------------------ */
/* commands from the player                                            */
/* ------------------------------------------------------------------ */

static void read_commands(std::shared_ptr<App> app)
{
    char line[256];
    while (fgets(line, sizeof line, stdin)) {
        auto s = app->session();
        int a = 0, x = 0, y = 0;
        char word[32];
        if (sscanf(line, "touch %d %d %d", &a, &x, &y) == 3) {
            if (s)
                s->inputs->touch(a, x, y);
        } else if (sscanf(line, "key %d %d", &a, &x) == 2) {
            if (s)
                s->inputs->key(a, x != 0);
        } else if (sscanf(line, "focus %31s", word) == 1) {
            if (s)
                s->video->setFocus(strcmp(word, "native") != 0);
        } else if (sscanf(line, "night %d", &a) == 1) {
            if (s)
                s->sensors->setNight(a != 0);
        }
    }
    log_msg("player closed the command pipe: exiting");
    _exit(0);
}

int main(int argc, char **argv)
{
    int opt;
    while ((opt = getopt(argc, argv, "s:d:a:n:")) != -1) {
        switch (opt) {
        case 's': {
            char x = 0;
            sscanf(optarg, "%dx%d%c", &cfg.width, &cfg.height, &x);
            cfg.full_hd = x == 'x';
            break;
        }
        case 'd': cfg.dpi = atoi(optarg); break;
        case 'a': cfg.alsa = optarg; break;
        case 'n': cfg.name = optarg; break;
        default:
            fprintf(stderr, "usage: %s [-s WxH[x]] [-d dpi] [-a alsa-device] [-n name]\n",
                    argv[0]);
            return 2;
        }
    }
    /* 1920x1080 only with -s 1920x1080x: not every phone encodes it, and a
       phone that cannot use the only offered size shows nothing */
    if (cfg.height >= 1080 && cfg.full_hd) {
        cfg.width = 1920;
        cfg.height = 1080;
    } else if (cfg.height >= 720) {
        cfg.width = 1280;
        cfg.height = 720;
    } else {
        cfg.width = 800;
        cfg.height = 480;
    }
    signal(SIGPIPE, SIG_IGN);
    /* aasdk's logger prints to stdout, which would corrupt the frame stream:
       keep the real stdout for frames and point fd 1 at stderr. */
    {
        int fd = dup(1);
        FILE *f = fd >= 0 ? fdopen(fd, "wb") : nullptr;
        if (!f) {
            fprintf(stderr, "bsp-aa: cannot duplicate stdout\n");
            return 1;
        }
        proto_out = f;
        dup2(2, 1);
    }
    aasdk::common::ModernLogger::getInstance().setLevel(getenv("BSP_AA_DEBUG") ? aasdk::common::LogLevel::DEBUG
                                                                                 : aasdk::common::LogLevel::WARN);
    log_msg("bsp-aa %s: video %dx%d, %d dpi, sound to %s", BSP_AA_VERSION, cfg.width, cfg.height, cfg.dpi,
         cfg.alsa.c_str());

    libusb_context *usb = nullptr;
    if (libusb_init(&usb) != 0) {
        send_status("error USB is not available");
        return 1;
    }
    mixer.start();

    boost::asio::io_service io;
    boost::asio::io_service::work work(io);
    std::vector<std::thread> threads;
    for (int i = 0; i < 2; i++)
        threads.emplace_back([usb, &io]() {
            timeval tv{ 1, 0 };
            while (!io.stopped())
                libusb_handle_events_timeout_completed(usb, &tv, nullptr);
        });
    for (int i = 0; i < 3; i++)
        threads.emplace_back([&io]() { io.run(); });

    auto app = std::make_shared<App>(io, usb);
    app->wait();
    read_commands(app);
    return 0;
}
