/* Host only: remux our video test pattern and generated four-note MP3. */
#define MINIMP4_IMPLEMENTATION
#include "avc/minimp4.h"
#define bs_t audio_bs
#define get_bits audio_get_bits
#define MINIMP3_IMPLEMENTATION
#define MINIMP3_ONLY_MP3
#include "minimp3.h"

static int rd(int64_t off, void *p, size_t n, void *f)
{
    return fseek(f, (long)off, 0) || fread(p, 1, n, f) != n;
}

static int wr(int64_t off, const void *p, size_t n, void *f)
{
    return fseek(f, (long)off, 0) || fwrite(p, 1, n, f) != n;
}

int main(void)
{
    FILE *in = fopen("build/video.mp4", "rb"), *a = fopen("TEST33.MP3", "rb"),
         *out = fopen("TEST35.MP4", "wb");
    assert(in && a && out);
    fseek(in, 0, 2);
    MP4D_demux_t d;
    assert(MP4D_open(&d, rd, in, ftell(in)));
    MP4D_track_t *t = d.track;
    printf("profile=%d frames=%u\n", t->CodecDescription.avc1.AVCProfileIndication,
           t->sample_count);
    MP4E_mux_t *m = MP4E_open(0, 0, out, wr);
    MP4E_track_t tr = {0};
    tr.track_media_kind = e_video;
    tr.object_type_indication = 0x21;
    tr.time_scale = 24000;
    tr.u.v.width = 640;
    tr.u.v.height = 360;
    tr.default_duration = 1000;
    memcpy(tr.language, "und", 4);
    assert(MP4E_add_track(m, &tr) == 0);
    int n;
    const void *p = MP4D_read_sps(&d, 0, 0, &n);
    assert(p && !MP4E_set_sps(m, 0, p, n));
    p = MP4D_read_pps(&d, 0, 0, &n);
    assert(p && !MP4E_set_pps(m, 0, p, n));
    tr.track_media_kind = e_audio;
    tr.object_type_indication = 0x6b;
    tr.time_scale = 44100;
    tr.u.a.channelcount = 2;
    tr.u.a.samplerate_hz = 44100;
    tr.default_duration = 1152;
    assert(MP4E_add_track(m, &tr) == 1);
    static unsigned char temp[1024 * 1024];
    for (unsigned i = 0; i < t->sample_count; i++) {
        unsigned len, ts, pts, dur;
        int key;
        uint64_t off = MP4D_frame_offset(&d, 0, i, &len, &ts, &pts, &dur, &key);
        assert(len && len <= sizeof temp && !rd(off, temp, len, in));
        assert(!MP4E_put_sample(m, 0, temp, len, 1000, key ? 1 : 0));
    }
    mp3dec_t dec = {0};
    int sz = (int)fread(temp, 1, sizeof temp, a);
    for (int i = 0; i < sz;) {
        mp3dec_frame_info_t info = {0};
        int k = mp3dec_decode_frame(&dec, temp + i, sz - i, 0, &info);
        if (info.frame_bytes <= 0)
            break;
        if (k)
            assert(!MP4E_put_sample(m, 1, temp + i + info.frame_offset,
                                    info.frame_bytes - info.frame_offset, k, 1));
        i += info.frame_bytes;
    }
    assert(!MP4E_close(m));
    fclose(out);
    fclose(in);
    fclose(a);
    MP4D_close(&d);
    return 0;
}
