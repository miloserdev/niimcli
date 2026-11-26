#include <getopt.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "image.h"
#include "printer.h"
#include "transport.h"

static void usage(FILE *out)
{
    fprintf(out,
            "Usage: niimprint [OPTIONS]\n"
            "\n"
            "Options:\n"
            "  -m, --model MODEL      b1|b18|b21|d11|d110|auto (default: b21)\n"
            "  -c, --conn CONN        usb|bluetooth (default: usb)\n"
            "  -a, --addr ADDR        Bluetooth MAC or serial device path\n"
            "  -d, --density N        print density 1..5 (default: 5)\n"
            "  -r, --rotate DEG       0|90|180|270 clockwise (default: 0)\n"
            "  -i, --image PATH       image to print, PNG or PNM\n"
            "      --width-mm MM      scale image to this physical width\n"
            "  -n, --dry-run          encode only, write 1-bit PBM to stdout\n"
            "      --info             query printer model and protocol, then exit\n"
            "      --reverse-feed     experimental 0x1E reverse feed\n"
            "                         (used alone if --image is omitted)\n"
            "      --serial-cmd TEXT  send text to the USB service console\n"
            "      --serial-eol MODE  crlf|cr|lf|none (default: crlf)\n"
            "  -v, --verbose          dump packets\n"
            "  -h, --help             show this help\n"
            "\n"
            "Images wider than the printhead are scaled down to fit.\n"
            "With -m auto the printer's real model, dpi and head width are queried.\n");
}

static int is_one_of(const char *v, const char *const *choices)
{
    for (; *choices; choices++)
        if (strcmp(v, *choices) == 0)
            return 1;
    return 0;
}

static int model_max_width(const char *model)
{
    if (strcmp(model, "d11") == 0 || strcmp(model, "d110") == 0)
        return 96;
    return 384;
}

static int scale_to_width(struct gray_image *img, int max_width, int dpi)
{
    if (img->w <= max_width)
        return 0;
    int nh = (int)(((long long)img->h * max_width + img->w / 2) / img->w);
    if (nh < 1)
        nh = 1;
    fprintf(stderr,
            "warning: image is %d px wide, scaling to %d px (%d mm at %d dpi)\n",
            img->w, max_width, max_width * 254 / (dpi * 10), dpi);
    return image_resize(img, max_width, nh);
}

static int apply_sizing(struct gray_image *img, double width_mm, int max_width,
                        int dpi)
{
    if (width_mm <= 0)
        return scale_to_width(img, max_width, dpi);

    int target = (int)(width_mm * (double)dpi / 25.4 + 0.5);
    if (target > max_width) {
        fprintf(stderr,
                "warning: %.1f mm needs %d px at %d dpi, head has %d px; "
                "using %d px\n",
                width_mm, target, dpi, max_width, max_width);
        target = max_width;
    }
    if (target < 1)
        target = 1;
    if (target == img->w)
        return 0;
    int nh = (int)(((long long)img->h * target + img->w / 2) / img->w);
    if (nh < 1)
        nh = 1;
    fprintf(stderr, "scaling image to %dx%d px (%.1f mm at %d dpi)\n", target, nh,
            (double)target * 25.4 / dpi, dpi);
    return image_resize(img, target, nh);
}

static int dump_pbm(const struct gray_image *img)
{
    size_t stride = ((size_t)img->w + 7) / 8;
    uint8_t *bits = malloc(stride * (size_t)img->h);
    if (!bits)
        return -1;
    if (image_to_bitmap(img, bits, stride) != 0) {
        free(bits);
        return -1;
    }
    printf("P4\n%d %d\n", img->w, img->h);
    fwrite(bits, 1, stride * (size_t)img->h, stdout);
    free(bits);
    return 0;
}

int main(int argc, char **argv)
{
    static const char *const models[] = {"b1",    "b18", "b21",
                                         "d11",   "d110", "auto", NULL};
    static const char *const conns[] = {"usb", "bluetooth", NULL};
    static const struct option opts[] = {
        {"model", required_argument, NULL, 'm'},
        {"conn", required_argument, NULL, 'c'},
        {"addr", required_argument, NULL, 'a'},
        {"density", required_argument, NULL, 'd'},
        {"rotate", required_argument, NULL, 'r'},
        {"image", required_argument, NULL, 'i'},
        {"dry-run", no_argument, NULL, 'n'},
        {"reverse-feed", no_argument, NULL, 1000},
        {"serial-cmd", required_argument, NULL, 1001},
        {"serial-eol", required_argument, NULL, 1002},
        {"info", no_argument, NULL, 1003},
        {"width-mm", required_argument, NULL, 1004},
        {"verbose", no_argument, NULL, 'v'},
        {"help", no_argument, NULL, 'h'},
        {NULL, 0, NULL, 0},
    };

    const char *model = "b21";
    const char *conn = "usb";
    const char *addr = NULL;
    const char *image = NULL;
    const char *serial_cmd = NULL;
    int density = 5;
    int rotate = 0;
    int verbose = 0;
    int dry_run = 0;
    int reverse_feed = 0;
    int eol_mode = 0;
    int info_mode = 0;
    double width_mm = 0;

    int opt;
    while ((opt = getopt_long(argc, argv, "m:c:a:d:r:i:nvh", opts, NULL)) != -1) {
        switch (opt) {
        case 'm':
            model = optarg;
            break;
        case 'c':
            conn = optarg;
            break;
        case 'a':
            addr = optarg;
            break;
        case 'd':
            density = atoi(optarg);
            break;
        case 'r':
            rotate = atoi(optarg);
            break;
        case 'i':
            image = optarg;
            break;
        case 'n':
            dry_run = 1;
            break;
        case 'v':
            verbose = 1;
            break;
        case 1000:
            reverse_feed = 1;
            break;
        case 1001:
            serial_cmd = optarg;
            break;
        case 1002:
            if (strcmp(optarg, "crlf") == 0)
                eol_mode = 0;
            else if (strcmp(optarg, "cr") == 0)
                eol_mode = 1;
            else if (strcmp(optarg, "lf") == 0)
                eol_mode = 2;
            else if (strcmp(optarg, "none") == 0)
                eol_mode = 3;
            else {
                fprintf(stderr, "error: --serial-eol must be crlf, cr, lf or none\n");
                return 2;
            }
            break;
        case 1003:
            info_mode = 1;
            break;
        case 1004:
            width_mm = atof(optarg);
            if (width_mm <= 0) {
                fprintf(stderr, "error: --width-mm must be positive\n");
                return 2;
            }
            break;
        case 'h':
            usage(stdout);
            return 0;
        default:
            usage(stderr);
            return 2;
        }
    }
    if (optind < argc) {
        fprintf(stderr, "error: unexpected argument: %s\n", argv[optind]);
        return 2;
    }
    if (!image && !reverse_feed && !serial_cmd && !info_mode) {
        fprintf(stderr, "error: --image is required\n");
        return 2;
    }
    if (dry_run && !image) {
        fprintf(stderr, "error: --dry-run requires --image\n");
        return 2;
    }
    if (serial_cmd && strcmp(conn, "usb") != 0) {
        fprintf(stderr, "error: --serial-cmd requires -c usb\n");
        return 2;
    }
    if (!is_one_of(model, models)) {
        fprintf(stderr, "error: unknown model '%s'\n", model);
        return 2;
    }
    if (!is_one_of(conn, conns)) {
        fprintf(stderr, "error: unknown connection type '%s'\n", conn);
        return 2;
    }
    if (density < 1 || density > 5) {
        fprintf(stderr, "error: density must be between 1 and 5\n");
        return 2;
    }
    if (rotate != 0 && rotate != 90 && rotate != 180 && rotate != 270) {
        fprintf(stderr, "error: rotation must be 0, 90, 180 or 270\n");
        return 2;
    }
    if (strcmp(conn, "bluetooth") == 0 && !addr) {
        fprintf(stderr, "error: --addr is required for bluetooth\n");
        return 2;
    }

    int model_auto = strcmp(model, "auto") == 0;
    if (model_auto && dry_run) {
        fprintf(stderr, "error: -m auto needs a connection, no --dry-run\n");
        return 2;
    }

    struct gray_image img = {0};
    char err[512];

    if (image && !serial_cmd) {
        if (!model_auto) {
            int density_limit = 5;
            if (strcmp(model, "b18") == 0 || strcmp(model, "d11") == 0 ||
                strcmp(model, "d110") == 0)
                density_limit = 3;
            if (density > density_limit) {
                fprintf(stderr,
                        "warning: %s only supports density up to %d, using %d\n",
                        model, density_limit, density_limit);
                density = density_limit;
            }
        }
        if (image_load_file(image, &img, err, sizeof(err)) != 0) {
            fprintf(stderr, "error: %s\n", err);
            return 1;
        }
        if (rotate != 0 && image_rotate_cw(&img, rotate) != 0) {
            fprintf(stderr, "error: rotation failed\n");
            image_free(&img);
            return 1;
        }
    }

    if (dry_run) {
        if (apply_sizing(&img, width_mm, model_max_width(model), 203) != 0) {
            fprintf(stderr, "error: out of memory\n");
            image_free(&img);
            return 1;
        }
        int rc = dump_pbm(&img);
        image_free(&img);
        if (rc != 0) {
            fprintf(stderr, "error: out of memory\n");
            return 1;
        }
        return 0;
    }

    char devpath[256];
    if (strcmp(conn, "usb") == 0 && !addr) {
        if (serial_autodetect(devpath, sizeof(devpath), err, sizeof(err)) != 0) {
            fprintf(stderr, "error: %s\n", err);
            image_free(&img);
            return 1;
        }
        addr = devpath;
    }

    struct transport t = {.fd = -1, .is_bluetooth = 0};
    int rc = strcmp(conn, "bluetooth") == 0
                 ? transport_open_bluetooth(&t, addr, err, sizeof(err))
                 : transport_open_serial(&t, addr, err, sizeof(err));
    if (rc != 0) {
        fprintf(stderr, "error: %s\n", err);
        image_free(&img);
        return 1;
    }

    struct printer prn;
    printer_init(&prn, &t, verbose);
    prn.reverse_feed = reverse_feed;

    if (serial_cmd) {
        if (verbose)
            fprintf(stderr, "serial console: printer must be off (charge mode)\n");
        ssize_t got = transport_console_command(&t, serial_cmd, eol_mode, err,
                                                sizeof(err));
        transport_close(&t);
        if (got < 0) {
            fprintf(stderr, "error: %s\n", err);
            return 1;
        }
        if (got == 0) {
            fprintf(stderr,
                    "no reply from the service console\n"
                    "check that the printer is off, on a USB data port, and try\n"
                    "--serial-eol lf or --serial-eol cr\n");
            return 1;
        }
        return 0;
    }

    int max_width = model_auto ? 0 : model_max_width(model);
    int dpi = 203;
    int printhead = max_width;
    enum printer_proto proto =
        (!model_auto && strcmp(model, "b1") == 0) ? PRINTER_PROTO_B1
                                                  : PRINTER_PROTO_LEGACY;

    if (info_mode || (model_auto && image)) {
        struct printer_info pi;
        if (printer_query_info(&prn, &pi, err, sizeof(err)) != 0) {
            fprintf(stderr, "error: %s\n", err);
            transport_close(&t);
            image_free(&img);
            return 1;
        }
        if (info_mode) {
            printf("model: %s (id 0x%04x)\n", pi.name, pi.model_id);
            printf("protocol: %d\n", pi.protocol);
            if (pi.dpi)
                printf("resolution: %d dpi\n", pi.dpi);
            if (pi.printhead)
                printf("printhead: %d px\n", pi.printhead);
            fflush(stdout);
            transport_close(&t);
            image_free(&img);
            return 0;
        }
        if (pi.printhead <= 0) {
            fprintf(stderr,
                    "error: unknown printer model (id 0x%04x), please pick -m "
                    "manually\n",
                    pi.model_id);
            transport_close(&t);
            image_free(&img);
            return 1;
        }
        max_width = pi.printhead;
        printhead = pi.printhead;
        dpi = pi.dpi ? pi.dpi : 203;
        proto = pi.proto;
        if (verbose)
            fprintf(stderr, "detected %s: %d dpi, head %d px, protocol %d\n",
                    pi.name, dpi, printhead, pi.protocol);
    }

    if (!image) {
        rc = printer_reverse_feed(&prn, err, sizeof(err));
        transport_close(&t);
        if (rc != 0) {
            fprintf(stderr, "error: %s\n", err);
            return 1;
        }
        if (verbose)
            fprintf(stderr, "reverse feed command accepted\n");
        return 0;
    }

    if (apply_sizing(&img, width_mm, max_width, dpi) != 0) {
        fprintf(stderr, "error: out of memory\n");
        transport_close(&t);
        image_free(&img);
        return 1;
    }
    if (verbose)
        fprintf(stderr, "image: %dx%d px, model %s, density %d, proto %d\n",
                img.w, img.h, model, density, (int)proto);

    rc = printer_print_image(&prn, &img, density, proto, printhead, err,
                             sizeof(err));
    transport_close(&t);
    image_free(&img);

    if (rc != 0) {
        fprintf(stderr, "error: %s\n", err);
        return 1;
    }
    return 0;
}
