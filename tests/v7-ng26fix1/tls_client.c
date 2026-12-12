// NG26-FIX1 PC test client: opens a URL with libavformat the way V7's mpv 0.34.1 does and reads packets.
// mpv gives FFmpeg tls_verify=1 and ca_file for the stream (stream_lavf.c mp_setup_av_network_options) and copies them
// into every nested open (demux_lavf.c nested_io_open: HLS playlists, segments and keys). FFmpeg's http.c reuses them
// for redirects (chained_options). This client does the same, so every TLS connection is opened as on the console.
// Usage: tls_client <url> <ca file>   Prints one line: "open=<result> packets=<n> tls=<what FFmpeg's TLS layer said>".
#include <libavformat/avformat.h>
#include <libavutil/dict.h>
#include <stdio.h>
#include <string.h>

static AVDictionary *propagate;
static int (*default_io_open)(struct AVFormatContext *, AVIOContext **, const char *, int, AVDictionary **);
static char tls_note[512] = "-";

static int nested_io_open(struct AVFormatContext *s, AVIOContext **pb, const char *url, int flags, AVDictionary **options) {
    const AVDictionaryEntry *cur = NULL;
    while ((cur = av_dict_get(propagate, "", cur, AV_DICT_IGNORE_SUFFIX))) {
        if (!*options || !av_dict_get(*options, cur->key, NULL, 0)) {
            av_dict_set(options, cur->key, cur->value, 0);
        }
    }
    return default_io_open(s, pb, url, flags, options);
}

static void log_cb(void *avcl, int level, const char *fmt, va_list vl) {
    (void) avcl;
    char line[512];
    vsnprintf(line, sizeof(line), fmt, vl);
    if (level <= AV_LOG_ERROR && (strstr(line, "mbedtls") || strstr(line, "0x2700") || strstr(line, "certificate"))) {
        line[strcspn(line, "\n")] = 0;
        snprintf(tls_note, sizeof(tls_note), "%s", line);
    }
}

int main(int argc, char **argv) {
    if (argc != 3) {
        fprintf(stderr, "usage: tls_client <url> <ca file>\n");
        return 2;
    }
    av_log_set_callback(log_cb);
    avformat_network_init();
    av_dict_set(&propagate, "tls_verify", "1", 0);
    av_dict_set(&propagate, "ca_file", argv[2], 0);
    av_dict_set(&propagate, "rw_timeout", "5000000", 0);
    AVFormatContext *ctx = avformat_alloc_context();
    default_io_open = ctx->io_open;
    ctx->io_open = nested_io_open;
    AVDictionary *opts = NULL;
    av_dict_copy(&opts, propagate, 0);
    int r = avformat_open_input(&ctx, argv[1], NULL, &opts);
    av_dict_free(&opts);
    int packets = 0;
    char err[128] = "ok";
    if (r < 0) {
        av_strerror(r, err, sizeof(err));
    } else {
        avformat_find_stream_info(ctx, NULL);
        AVPacket *pkt = av_packet_alloc();
        while (packets < 200 && av_read_frame(ctx, pkt) >= 0) {
            packets++;
            av_packet_unref(pkt);
        }
        av_packet_free(&pkt);
        avformat_close_input(&ctx);
    }
    printf("open=%s packets=%d tls=%s\n", err, packets, tls_note);
    av_dict_free(&propagate);
    return 0;
}
