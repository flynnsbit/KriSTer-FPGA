/* vjpad: create two virtual joysticks (js0, js1) via /dev/uinput on KV260.
 * stdin lines: "<cab 0|1> <a|b> <code> <value>"  (a=abs axis, b=button), "q" quit.
 * Axes: 0 LX, 2 LT(-32767..32767), 5 RT, 6 hat X, 7 hat Y. Buttons: 0 A,1 B,2 X,3 Y,4 LB,5 RB,6 select,7 start. */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <linux/uinput.h>
static int fd[2];
static void emit(int f, int type, int code, int val) {
    struct input_event ev; memset(&ev, 0, sizeof ev);
    ev.type = type; ev.code = code; ev.value = val;
    if (write(f, &ev, sizeof ev) < 0) perror("write");
}
static int mk(int cab) {
    int f = open("/dev/uinput", O_WRONLY | O_NONBLOCK);
    if (f < 0) { perror("uinput"); exit(1); }
    ioctl(f, UI_SET_EVBIT, EV_KEY);
    ioctl(f, UI_SET_EVBIT, EV_ABS);
    int btns[] = {BTN_A, BTN_B, BTN_X, BTN_Y, BTN_TL, BTN_TR, BTN_SELECT, BTN_START, BTN_MODE};
    for (unsigned i = 0; i < sizeof btns / sizeof btns[0]; i++) ioctl(f, UI_SET_KEYBIT, btns[i]);
    struct uinput_abs_setup as;
    int axes[] = {ABS_X, ABS_Y, ABS_Z, ABS_RX, ABS_RY, ABS_RZ, ABS_HAT0X, ABS_HAT0Y};
    for (unsigned i = 0; i < sizeof axes / sizeof axes[0]; i++) {
        memset(&as, 0, sizeof as);
        as.code = axes[i];
        if (axes[i] == ABS_HAT0X || axes[i] == ABS_HAT0Y) { as.absinfo.minimum = -1; as.absinfo.maximum = 1; }
        else if (axes[i] == ABS_Z || axes[i] == ABS_RZ) { as.absinfo.minimum = -32767; as.absinfo.maximum = 32767; as.absinfo.value = -32767; }
        else { as.absinfo.minimum = -32767; as.absinfo.maximum = 32767; }
        ioctl(f, UI_ABS_SETUP, &as);
    }
    struct uinput_setup us; memset(&us, 0, sizeof us);
    us.id.bustype = BUS_USB; us.id.vendor = 0x045e; us.id.product = 0x028e + cab;
    snprintf(us.name, sizeof us.name, "VJPad Cab%d", cab);
    ioctl(f, UI_DEV_SETUP, &us);
    ioctl(f, UI_DEV_CREATE);
    return f;
}
int main(void) {
    fd[0] = mk(0); fd[1] = mk(1);
    printf("ready\n"); fflush(stdout);
    char line[64];
    while (fgets(line, sizeof line, stdin)) {
        int cab, code, val; char t;
        if (line[0] == 'q') break;
        if (sscanf(line, "%d %c %d %d", &cab, &t, &code, &val) != 4) continue;
        if (cab < 0 || cab > 1) continue;
        emit(fd[cab], t == 'a' ? EV_ABS : EV_KEY, code, val);
        emit(fd[cab], EV_SYN, SYN_REPORT, 0);
    }
    for (int c = 0; c < 2; c++) { ioctl(fd[c], UI_DEV_DESTROY); close(fd[c]); }
    return 0;
}
