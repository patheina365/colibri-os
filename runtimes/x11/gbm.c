/* libgbm.so.1 for the X11 runtime: a stand-in that says "no graphics card here".

   Xwayland asks Mesa's libgbm for buffers on the graphics card (Glamor, 3D-drawn X windows). The real
   libgbm brings Mesa's drivers and LLVM along: some 170 MB, loaded into every Xwayland. Colibri draws
   X windows in memory (Xwayland -shm), so this library only answers "no device": Xwayland then uses
   shared memory, as it does on any PC without 3D drivers. With a real driver (the GPU work) Mesa's
   libgbm takes its place. */
#include <stddef.h>
#include <stdint.h>

struct gbm_device;
struct gbm_bo;

struct gbm_device *gbm_create_device(int fd) { (void)fd; return NULL; }
void gbm_device_destroy(struct gbm_device *d) { (void)d; }
const char *gbm_device_get_backend_name(struct gbm_device *d) { (void)d; return "none"; }
struct gbm_bo *gbm_bo_create(struct gbm_device *d, uint32_t w, uint32_t h, uint32_t format, uint32_t flags) {
    (void)d; (void)w; (void)h; (void)format; (void)flags; return NULL;
}
struct gbm_bo *gbm_bo_create_with_modifiers2(struct gbm_device *d, uint32_t w, uint32_t h, uint32_t format,
                                             const uint64_t *mods, unsigned count, uint32_t flags) {
    (void)d; (void)w; (void)h; (void)format; (void)mods; (void)count; (void)flags; return NULL;
}
struct gbm_bo *gbm_bo_import(struct gbm_device *d, uint32_t type, void *buffer, uint32_t flags) {
    (void)d; (void)type; (void)buffer; (void)flags; return NULL;
}
void gbm_bo_destroy(struct gbm_bo *bo) { (void)bo; }
int gbm_bo_get_fd(struct gbm_bo *bo) { (void)bo; return -1; }
int gbm_bo_get_fd_for_plane(struct gbm_bo *bo, int plane) { (void)bo; (void)plane; return -1; }
uint32_t gbm_bo_get_format(struct gbm_bo *bo) { (void)bo; return 0; }
uint32_t gbm_bo_get_width(struct gbm_bo *bo) { (void)bo; return 0; }
uint32_t gbm_bo_get_height(struct gbm_bo *bo) { (void)bo; return 0; }
uint64_t gbm_bo_get_modifier(struct gbm_bo *bo) { (void)bo; return 0; }
uint32_t gbm_bo_get_offset(struct gbm_bo *bo, int plane) { (void)bo; (void)plane; return 0; }
int gbm_bo_get_plane_count(struct gbm_bo *bo) { (void)bo; return 0; }
uint32_t gbm_bo_get_stride(struct gbm_bo *bo) { (void)bo; return 0; }
uint32_t gbm_bo_get_stride_for_plane(struct gbm_bo *bo, int plane) { (void)bo; (void)plane; return 0; }
