#include <errno.h>
#include <fcntl.h>
#include <linux/videodev2.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

static void enum_dev(const char *path) {
    int fd = open(path, O_RDWR);
    if (fd < 0) { perror(path); return; }
    printf("== %s\n", path);
    struct v4l2_fmtdesc fmt;
    memset(&fmt, 0, sizeof fmt);
    fmt.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    while (ioctl(fd, VIDIOC_ENUM_FMT, &fmt) == 0) {
        printf("fmt[%u] %.4s %s\n", fmt.index, (char *)&fmt.pixelformat, fmt.description);
        struct v4l2_frmsizeenum fs;
        memset(&fs, 0, sizeof fs);
        fs.pixel_format = fmt.pixelformat;
        while (ioctl(fd, VIDIOC_ENUM_FRAMESIZES, &fs) == 0) {
            if (fs.type == V4L2_FRMSIZE_TYPE_DISCRETE)
                printf("  %ux%u\n", fs.discrete.width, fs.discrete.height);
            else
                printf("  size type %u\n", fs.type);
            fs.index++;
        }
        fmt.index++;
    }
    close(fd);
}

static int capture(const char *path, int w, int h, const char *out) {
    int fd = open(path, O_RDWR);
    if (fd < 0) { perror(path); return 1; }
    struct v4l2_format format;
    memset(&format, 0, sizeof format);
    format.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    format.fmt.pix.width = w;
    format.fmt.pix.height = h;
    format.fmt.pix.pixelformat = v4l2_fourcc('Y', 'U', 'Y', 'V');
    format.fmt.pix.field = V4L2_FIELD_NONE;
    if (ioctl(fd, VIDIOC_S_FMT, &format) < 0) {
        perror("VIDIOC_S_FMT");
        close(fd);
        return 1;
    }
    printf("negotiated %ux%u fourcc %.4s bytesperline %u sizeimage %u\n",
           format.fmt.pix.width, format.fmt.pix.height,
           (char *)&format.fmt.pix.pixelformat,
           format.fmt.pix.bytesperline, format.fmt.pix.sizeimage);

    struct v4l2_requestbuffers req;
    memset(&req, 0, sizeof req);
    req.count = 2;
    req.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    req.memory = V4L2_MEMORY_MMAP;
    if (ioctl(fd, VIDIOC_REQBUFS, &req) < 0) { perror("REQBUFS"); close(fd); return 1; }

    void *maps[4];
    unsigned lens[4];
    unsigned nbuf = req.count < 4 ? req.count : 4;
    for (unsigned i = 0; i < nbuf; i++) {
        struct v4l2_buffer buf;
        memset(&buf, 0, sizeof buf);
        buf.type = req.type;
        buf.memory = V4L2_MEMORY_MMAP;
        buf.index = i;
        if (ioctl(fd, VIDIOC_QUERYBUF, &buf) < 0) { perror("QUERYBUF"); return 1; }
        maps[i] = mmap(NULL, buf.length, PROT_READ | PROT_WRITE, MAP_SHARED, fd, buf.m.offset);
        if (maps[i] == MAP_FAILED) { perror("mmap"); return 1; }
        lens[i] = buf.length;
        if (ioctl(fd, VIDIOC_QBUF, &buf) < 0) { perror("QBUF"); return 1; }
    }
    enum v4l2_buf_type type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    if (ioctl(fd, VIDIOC_STREAMON, &type) < 0) { perror("STREAMON"); return 1; }

    for (int n = 0; n < 8; n++) {
        struct v4l2_buffer buf;
        memset(&buf, 0, sizeof buf);
        buf.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        buf.memory = V4L2_MEMORY_MMAP;
        if (ioctl(fd, VIDIOC_DQBUF, &buf) < 0) { perror("DQBUF"); break; }
        printf("frame %d index %u bytesused %u seq %u\n", n, buf.index, buf.bytesused, buf.sequence);
        if (n == 5) {
            FILE *f = fopen(out, "wb");
            if (!f) { perror(out); return 1; }
            fwrite(maps[buf.index], 1, buf.bytesused, f);
            fclose(f);
            printf("wrote %s (%u bytes)\n", out, buf.bytesused);
        }
        if (ioctl(fd, VIDIOC_QBUF, &buf) < 0) { perror("QBUF2"); break; }
    }
    ioctl(fd, VIDIOC_STREAMOFF, &type);
    close(fd);
    return 0;
}

int main(int argc, char **argv) {
    if (argc >= 2 && strcmp(argv[1], "enum") == 0) {
        enum_dev("/dev/video0");
        enum_dev("/dev/video1");
        return 0;
    }
    const char *dev = argc > 1 ? argv[1] : "/dev/video0";
    int w = argc > 2 ? atoi(argv[2]) : 256;
    int h = argc > 3 ? atoi(argv[3]) : 392;
    const char *out = argc > 4 ? argv[4] : "/tmp/hikframe.raw";
    return capture(dev, w, h, out);
}
