p = "/home/flynnsbit/voodoo-stage/phase8_games/batch3_fast/src/drm_scanout.c"
s = open(p).read()
s = s.replace("#include <unistd.h>", "#include <unistd.h>\n#include <poll.h>", 1)
s = s.replace(
    "        if (!plane_format_switched) {",
    "        { struct pollfd pfd = { .fd = bufs[idx].prime, .events = POLLOUT }; poll(&pfd, 1, 200); }\n        if (!plane_format_switched) {",
    1
)
old = "void drm_scanout_present(int vsync) {\n    double t0 = drm_now_ms();\n    glFinish();"
new = """static int sync_finish_mode = -1;
void drm_scanout_present(int vsync) {
    if (sync_finish_mode < 0) {
        const char *e = getenv("VOODOO_SYNC_FINISH");
        sync_finish_mode = (e && e[0] == '1') ? 1 : 0;
        printf("drm: present sync_finish=%d (async glFlush+dmabuf-poll=%d)\\n", sync_finish_mode, !sync_finish_mode);
        fflush(stdout);
    }
    double t0 = drm_now_ms();
    if (sync_finish_mode || prof_pres_n == 0u) glFinish(); else glFlush();"""
assert old in s
s = s.replace(old, new, 1)
open(p, "w").write(s)
print("DRM_PATCH_OK")
