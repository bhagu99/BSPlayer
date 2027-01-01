/* drmcompat.h - the parts of <drm/drm.h> and <drm/drm_mode.h> that gfx.c needs
 * and Linux 3.4 headers lack (see oldkernel.h). Values from the kernel's
 * include/uapi/drm; nothing here takes effect with newer headers. */
#ifndef TM_DRMCOMPAT_H
#define TM_DRMCOMPAT_H

#include <drm/drm.h>
#include <drm/drm_mode.h>

#ifndef DRM_IOCTL_MODE_OBJ_GETPROPERTIES /* 3.5 */
struct drm_mode_obj_get_properties {
    __u64 props_ptr;
    __u64 prop_values_ptr;
    __u32 count_props;
    __u32 obj_id;
    __u32 obj_type;
};
#define DRM_IOCTL_MODE_OBJ_GETPROPERTIES DRM_IOWR(0xB9, struct drm_mode_obj_get_properties)
#endif
#ifndef DRM_MODE_OBJECT_PLANE
#define DRM_MODE_OBJECT_PLANE 0xeeeeeeee
#endif

#ifndef DRM_IOCTL_SET_CLIENT_CAP /* 3.13 */
struct drm_set_client_cap {
    __u64 capability;
    __u64 value;
};
#define DRM_IOCTL_SET_CLIENT_CAP DRM_IOW(0x0d, struct drm_set_client_cap)
#endif
#ifndef DRM_CLIENT_CAP_UNIVERSAL_PLANES
#define DRM_CLIENT_CAP_UNIVERSAL_PLANES 2
#endif
#ifndef DRM_CLIENT_CAP_ATOMIC
#define DRM_CLIENT_CAP_ATOMIC 3
#endif

#ifndef DRM_IOCTL_MODE_ATOMIC /* 4.0 */
struct drm_mode_atomic {
    __u32 flags;
    __u32 count_objs;
    __u64 objs_ptr;
    __u64 count_props_ptr;
    __u64 props_ptr;
    __u64 prop_values_ptr;
    __u64 reserved;
    __u64 user_data;
};
#define DRM_IOCTL_MODE_ATOMIC DRM_IOWR(0xBC, struct drm_mode_atomic)
#endif
#ifndef DRM_MODE_ATOMIC_TEST_ONLY
#define DRM_MODE_ATOMIC_TEST_ONLY 0x0100
#endif

#endif
