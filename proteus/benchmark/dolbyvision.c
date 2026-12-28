// Makes a Dolby Vision film with 576 colour fields, to compare the renderers:
//
//   gcc -O2 dolbyvision.c -o dolbyvision -lavformat -lavcodec -lavutil -lm
//   ./dolbyvision 5 film.mkv     profile 5, which can't be shown without the extra data
//   ./dolbyvision 8 film.mkv     profile 8.1, which is ordinary HDR too
//
// The extra data uses polynomials and weights of every order, and changes after half of the 24
// pictures. Needs an FFmpeg with libx265.
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/dovi_meta.h>
#include <libavutil/opt.h>
#include <stdlib.h>
#include <stdio.h>
#define W 1920
#define H 1080
#define CHK(x) do { int e = (x); if (e < 0) { fprintf(stderr, "%s: %s\n", #x, av_err2str(e)); exit(1); } } while (0)
static AVRational q(double v, int den) { return (AVRational){ lrint(v * den), den }; }
static int profile;
static void meta(AVFrame *f, int scene) {
    size_t size; AVDOVIMetadata *d = av_dovi_metadata_alloc(&size);
    AVBufferRef *b = av_buffer_create((uint8_t *)d, size, NULL, NULL, 0);
    AVDOVIRpuDataHeader *h = av_dovi_get_header(d); AVDOVIDataMapping *m = av_dovi_get_mapping(d); AVDOVIColorMetadata *c = av_dovi_get_color(d);
    h->rpu_type = 2; h->rpu_format = 18; h->vdr_rpu_profile = 0; h->vdr_rpu_level = 0; h->chroma_resampling_explicit_filter_flag = 0;
    h->coef_data_type = 0; h->coef_log2_denom = 23; h->vdr_rpu_normalized_idc = 1; h->bl_video_full_range_flag = profile == 5; h->bl_bit_depth = 10; h->el_bit_depth = 10; h->vdr_bit_depth = 12; h->disable_residual_flag = 1;
    m->vdr_rpu_id = 0; m->mapping_color_space = 0; m->mapping_chroma_format_idc = 0; m->nlq_method_idc = AV_DOVI_NLQ_NONE; m->num_x_partitions = 1; m->num_y_partitions = 1;
    const double one = 1 << 23; double g = scene ? 1.06 : 1.0;
    AVDOVIReshapingCurve *y = &m->curves[0]; const int pv[5] = {0, 200, 450, 700, 1023}; const double po[4][3] = {{0.0, 0.9, 0.35}, {0.012, 0.92, 0.12}, {-0.02, 1.05, -0.01}, {0.03, 0.95, 0.02}};
    y->num_pivots = 5; for (int i = 0; i < 5; i++) y->pivots[i] = pv[i];
    for (int i = 0; i < 4; i++) { y->mapping_idc[i] = AV_DOVI_MAPPING_POLYNOMIAL; y->poly_order[i] = 2; for (int k = 0; k < 3; k++) y->poly_coef[i][k] = lrint(po[i][k] * g * one); }
    for (int n = 1; n < 3; n++) { AVDOVIReshapingCurve *u = &m->curves[n]; int pieces = n == 2 ? 2 : 1; u->num_pivots = pieces + 1; u->pivots[0] = 0; u->pivots[1] = pieces == 2 ? 512 : 1023; u->pivots[2] = 1023;
        for (int i = 0; i < pieces; i++) { u->mapping_idc[i] = AV_DOVI_MAPPING_MMR; u->mmr_order[i] = n == 1 ? 3 : 1 + i; u->mmr_constant[i] = lrint((0.02 - 0.01 * i) * one);
            const double w[7] = {0.04, 0.9, 0.05, -0.06, 0.03, 0.05, -0.02}, v[7] = {0.03, 0.02, 0.92, 0.05, -0.04, 0.03, 0.02};
            for (int o = 0; o < u->mmr_order[i]; o++) for (int k = 0; k < 7; k++) u->mmr_coef[i][o][k] = lrint((n == 1 ? w : v)[k] * g * (o ? 0.06 * (o == 2 ? -1 : 1) : 1) * one); } }
    const double yr[9] = {1, 0.0976, 0.2052, 1, -0.1139, 0.1332, 1, 0.0326, -0.6769}, rl[9] = {0.96, 0.02, 0.02, 0.02, 0.96, 0.02, 0.02, 0.02, 0.96};
    for (int i = 0; i < 9; i++) { c->ycc_to_rgb_matrix[i] = q(yr[i], 1 << 13); c->rgb_to_lms_matrix[i] = q(rl[i], 1 << 14); }
    c->ycc_to_rgb_offset[0] = q(0, 1 << 28); c->ycc_to_rgb_offset[1] = c->ycc_to_rgb_offset[2] = q(0.5, 1 << 28);
    c->dm_metadata_id = scene; c->scene_refresh_flag = 1; c->signal_eotf = 65535; c->signal_bit_depth = 12; c->signal_color_space = 2; c->signal_full_range_flag = 1; c->source_min_pq = 62; c->source_max_pq = 3079; c->source_diagonal = 42;
    if (!av_frame_new_side_data_from_buf(f, AV_FRAME_DATA_DOVI_METADATA, b)) exit(1);
}
int main(int n, char **a) {
    if (n < 3) return 1;
    profile = atoi(a[1]); a++; int five = profile == 5;
    AVFormatContext *o; CHK(avformat_alloc_output_context2(&o, NULL, NULL, a[1]));
    const AVCodec *k = avcodec_find_encoder_by_name("libx265"); AVCodecContext *c = avcodec_alloc_context3(k); AVStream *s = avformat_new_stream(o, NULL);
    c->width = W; c->height = H; c->pix_fmt = AV_PIX_FMT_YUV420P10; c->time_base = (AVRational){1, 24}; c->framerate = (AVRational){24, 1}; c->color_range = five ? AVCOL_RANGE_JPEG : AVCOL_RANGE_MPEG; c->colorspace = five ? AVCOL_SPC_IPT_C2 : AVCOL_SPC_BT2020_NCL; c->color_trc = five ? AVCOL_TRC_UNSPECIFIED : AVCOL_TRC_SMPTE2084; c->color_primaries = five ? AVCOL_PRI_UNSPECIFIED : AVCOL_PRI_BT2020; c->gop_size = 12;
    c->flags |= AV_CODEC_FLAG_GLOBAL_HEADER; c->strict_std_compliance = FF_COMPLIANCE_EXPERIMENTAL; c->rc_max_rate = 40000000; c->rc_buffer_size = 40000000;
    CHK(av_opt_set(c->priv_data, "dolbyvision", "1", 0)); CHK(av_opt_set(c->priv_data, "preset", "ultrafast", 0)); CHK(av_opt_set(c->priv_data, "x265-params", five ? "log-level=error:qp=4:hdr10=0" : "log-level=error:qp=4:hdr10=1:master-display=G(13250,34500)B(7500,3000)R(34000,16000)WP(15635,16450)L(10000000,1):max-cll=1000,400", 0));
    CHK(avcodec_open2(c, k, NULL)); CHK(avcodec_parameters_from_context(s->codecpar, c)); s->time_base = c->time_base; CHK(avio_open(&o->pb, a[1], AVIO_FLAG_WRITE)); CHK(avformat_write_header(o, NULL));
    AVPacket *p = av_packet_alloc(); srand(5); int v[576][3];
    for (int i = 0; i < 576; i++) { v[i][0] = i < 64 ? i * 1023 / 63 : rand() % 1024; int r = i % 3 ? 420 : 160; for (int j = 1; j < 3; j++) v[i][j] = i < 64 ? 512 : 512 + (rand() % (2 * r)) - r; }
    for (int t = 0; t <= 24; t++) { AVFrame *f = NULL;
        if (t < 24) { f = av_frame_alloc(); f->width = W; f->height = H; f->format = c->pix_fmt; f->pts = t; f->color_range = c->color_range; f->colorspace = c->colorspace; CHK(av_frame_get_buffer(f, 0));
            for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) { int i = y / 60 * 32 + x / 60; ((uint16_t *)(f->data[0] + y * f->linesize[0]))[x] = v[i][0]; if (!(x & 1) && !(y & 1)) for (int j = 1; j < 3; j++) ((uint16_t *)(f->data[j] + y / 2 * f->linesize[j]))[x / 2] = v[i][j]; }
            meta(f, t >= 12); }
        CHK(avcodec_send_frame(c, f)); while (avcodec_receive_packet(c, p) >= 0) { p->stream_index = 0; av_packet_rescale_ts(p, c->time_base, s->time_base); CHK(av_interleaved_write_frame(o, p)); } av_frame_free(&f); }
    CHK(av_write_trailer(o)); return 0; }
