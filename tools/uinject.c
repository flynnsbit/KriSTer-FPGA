/* uinject: create virtual USB keyboard via /dev/uinput; read lines from stdin:
 * "k <code>" press+release key, "d <code>" down, "u <code>" up, "s <ms>" sleep, "q" quit */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <linux/uinput.h>
static int fd;
static void emit(int type, int code, int val) {
    struct input_event ev; memset(&ev, 0, sizeof ev);
    ev.type = type; ev.code = code; ev.value = val;
    if (write(fd, &ev, sizeof ev) < 0) perror("write");
}
int main(void) {
    fd = open("/dev/uinput", O_WRONLY | O_NONBLOCK);
    if (fd < 0) { perror("uinput"); return 1; }
    ioctl(fd, UI_SET_EVBIT, EV_KEY);
    for (int k = 1; k < 128; k++) ioctl(fd, UI_SET_KEYBIT, k);
    struct uinput_setup us; memset(&us, 0, sizeof us);
    us.id.bustype = BUS_USB; us.id.vendor = 0x1234; us.id.product = 0x5678;
    strcpy(us.name, "USB Keyboard");
    ioctl(fd, UI_DEV_SETUP, &us);
    ioctl(fd, UI_DEV_CREATE);
    printf("ready\n"); fflush(stdout);
    char line[64];
    while (fgets(line, sizeof line, stdin)) {
        char c; int v = 0;
        if (sscanf(line, " %c %d", &c, &v) < 1) continue;
        if (c == 'q') break;
        if (c == 's') { usleep(v * 1000); }
        else if (c == 'd') { emit(EV_KEY, v, 1); emit(EV_SYN, SYN_REPORT, 0); }
        else if (c == 'u') { emit(EV_KEY, v, 0); emit(EV_SYN, SYN_REPORT, 0); }
        else if (c == 'k') {
            emit(EV_KEY, v, 1); emit(EV_SYN, SYN_REPORT, 0); usleep(80000);
            emit(EV_KEY, v, 0); emit(EV_SYN, SYN_REPORT, 0);
        }
        printf("ok %c %d\n", c, v); fflush(stdout);
    }
    sleep(1);
    ioctl(fd, UI_DEV_DESTROY);
    close(fd);
    return 0;
}
