#include <errno.h>
#include <fcntl.h>
#include <linux/usbdevice_fs.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/ioctl.h>

static int fd = -1;
static int claimed[2];

static void restore(void) {
    if (fd < 0) return;
    for (int i = 0; i < 2; i++) {
        if (!claimed[i]) continue;
        unsigned int ifno = i;
        ioctl(fd, USBDEVFS_RELEASEINTERFACE, &ifno);
        struct usbdevfs_ioctl cmd = { .ifno = i, .ioctl_code = USBDEVFS_CONNECT, .data = NULL };
        int r = ioctl(fd, USBDEVFS_IOCTL, &cmd);
        fprintf(stderr, "reconnect if%d -> %d (%s)\n", i, r, r < 0 ? strerror(errno) : "ok");
        claimed[i] = 0;
    }
    close(fd);
    fd = -1;
}

static int ctrl(uint8_t rt, uint8_t req, uint16_t val, uint16_t idx, void *data, uint16_t len) {
    struct usbdevfs_ctrltransfer c = {
        .bRequestType = rt, .bRequest = req, .wValue = val, .wIndex = idx,
        .wLength = len, .timeout = 1000, .data = data
    };
    return ioctl(fd, USBDEVFS_CONTROL, &c);
}

static int bulk(void *data, unsigned len) {
    struct usbdevfs_bulktransfer b = {
        .ep = 0x81, .len = len, .timeout = 1000, .data = data
    };
    return ioctl(fd, USBDEVFS_BULK, &b);
}

static void hex(const char *tag, const uint8_t *p, int n) {
    printf("%s (%d)", tag, n);
    int m = n > 48 ? 48 : n;
    for (int i = 0; i < m; i++) printf(" %02x", p[i]);
    if (n > m) printf(" ...");
    printf("\n");
}

int main(int argc, char **argv) {
    const char *path = argc > 1 ? argv[1] : "/dev/bus/usb/001/003";
    int frame_index = argc > 2 ? atoi(argv[2]) : 1;
    int format_index = 1;
    uint32_t interval = 400000;
    atexit(restore);
    fd = open(path, O_RDWR);
    if (fd < 0) { perror(path); return 1; }

    for (int i = 1; i >= 0; i--) {
        struct usbdevfs_disconnect_claim dc;
        memset(&dc, 0, sizeof dc);
        dc.interface = i;
        int r = ioctl(fd, USBDEVFS_DISCONNECT_CLAIM, &dc);
        printf("disconnect-claim if%d -> %d (%s)\n", i, r, r < 0 ? strerror(errno) : "ok");
        if (r == 0) claimed[i] = 1;
        else {
            unsigned int ifno = i;
            r = ioctl(fd, USBDEVFS_CLAIMINTERFACE, &ifno);
            printf("claim if%d -> %d (%s)\n", i, r, r < 0 ? strerror(errno) : "ok");
            if (r == 0) claimed[i] = 1;
        }
    }
    if (!claimed[1]) return 1;

    uint8_t probe[34];
    memset(probe, 0, sizeof probe);
    probe[0] = 0x01;
    probe[2] = format_index;
    probe[3] = frame_index;
    probe[4] = interval & 0xff;
    probe[5] = (interval >> 8) & 0xff;
    probe[6] = (interval >> 16) & 0xff;
    probe[7] = (interval >> 24) & 0xff;
    int r = ctrl(0x21, 0x01, 0x0100, 1, probe, 26);
    printf("PROBE SET 26 -> %d (%s)\n", r, r < 0 ? strerror(errno) : "ok");
    if (r < 0) {
        r = ctrl(0x21, 0x01, 0x0100, 1, probe, 34);
        printf("PROBE SET 34 -> %d (%s)\n", r, r < 0 ? strerror(errno) : "ok");
    }
    uint8_t resp[34];
    memset(resp, 0, sizeof resp);
    int g = ctrl(0xA1, 0x81, 0x0100, 1, resp, 34);
    printf("PROBE GET -> %d (%s)\n", g, g < 0 ? strerror(errno) : "ok");
    if (g > 0) hex("probe", resp, g);
    if (g >= 26) {
        uint32_t maxFrame = resp[18] | (resp[19] << 8) | (resp[20] << 16) | (resp[21] << 24);
        uint32_t maxPay = resp[22] | (resp[23] << 8) | (resp[24] << 16) | (resp[25] << 24);
        printf("maxVideoFrameSize=%u maxPayloadTransferSize=%u\n", maxFrame, maxPay);
    }
    uint8_t *commit = g >= 26 ? resp : probe;
    int clen = g >= 26 ? g : 26;
    r = ctrl(0x21, 0x01, 0x0200, 1, commit, clen);
    printf("COMMIT -> %d (%s)\n", r, r < 0 ? strerror(errno) : "ok");
    if (r < 0) return 1;

    uint8_t chunk[32 * 1024];
    uint8_t frame[512 * 1024];
    int framePos = 0;
    int lastFid = -1;
    int expectHeader = 1;
    int delivered = 0;
    int saved = 0;
    for (int tries = 0; tries < 400 && saved < 2; tries++) {
        int n = bulk(chunk, sizeof chunk);
        if (n < 0) {
            if (errno == ETIMEDOUT) { printf("timeout at try %d delivered %d\n", tries, delivered); continue; }
            printf("bulk -> %d (%s)\n", n, strerror(errno));
            break;
        }
        if (n == 0) { expectHeader = 1; continue; }
        if (delivered == 0 && tries < 3) {
            printf("xfer %d len %d head %02x %02x\n", tries, n, chunk[0], n > 1 ? chunk[1] : 0);
        }
        int payloadOff = 0;
        int payloadLen = n;
        if (expectHeader) {
            int hlen = chunk[0];
            if (hlen < 2 || hlen > 12 || hlen > n) {
                framePos = 0;
                expectHeader = n < (int)sizeof chunk;
                continue;
            }
            int flags = chunk[1];
            int fid = flags & 1;
            int eof = flags & 2;
            int err = flags & 0x40;
            if (err) framePos = 0;
            if (lastFid != -1 && fid != lastFid && framePos > 0) {
                printf("FID flip frame %d bytes\n", framePos);
                if (framePos > 1000 && saved < 2) {
                    char name[64];
                    snprintf(name, sizeof name, "/tmp/hikframe_%d.bin", framePos);
                    FILE *f = fopen(name, "wb");
                    fwrite(frame, 1, framePos, f);
                    fclose(f);
                    printf("saved %s\n", name);
                    saved++;
                }
                delivered++;
                framePos = 0;
            }
            lastFid = fid;
            payloadOff = hlen;
            payloadLen = n - hlen;
            if (payloadLen > 0 && framePos + payloadLen <= (int)sizeof frame) {
                memcpy(frame + framePos, chunk + payloadOff, payloadLen);
                framePos += payloadLen;
            } else if (payloadLen > 0) framePos = 0;
            if (eof && framePos > 0) {
                printf("EOF frame %d bytes fid %d\n", framePos, fid);
                char name[64];
                snprintf(name, sizeof name, "/tmp/hikframe_%d.bin", framePos);
                FILE *f = fopen(name, "wb");
                if (f) { fwrite(frame, 1, framePos, f); fclose(f); printf("saved %s\n", name); }
                saved++;
                delivered++;
                framePos = 0;
            }
            expectHeader = n < (int)sizeof chunk;
        } else {
            if (framePos + n <= (int)sizeof frame) {
                memcpy(frame + framePos, chunk, n);
                framePos += n;
            } else framePos = 0;
            expectHeader = n < (int)sizeof chunk;
        }
    }
    printf("done delivered %d pos %d\n", delivered, framePos);
    return saved ? 0 : 2;
}
