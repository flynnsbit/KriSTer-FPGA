#ifndef DRM_SCANOUT_H
#define DRM_SCANOUT_H
#include <stdint.h>
int drm_scanout_init(int width, int height);
void drm_scanout_present(int vsync);
void drm_scanout_blit(unsigned src_tex, int src_w, int src_h);
void drm_scanout_set_alpha(uint32_t alpha);
void drm_scanout_shutdown(void);
void drm_scanout_dump(const char *path);
unsigned drm_scanout_fbo(void);
void drm_scanout_probe(unsigned swap_no);
#endif
