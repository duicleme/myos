#include <cstdio>
#include <mfidl.h>
#include <mfapi.h>
#include <mfreadwrite.h>
#include <cmath>
#define OK(f)                                                                                      \
    if (FAILED(hr = (f))) {                                                                        \
        printf("%d %lx", __LINE__, hr);                                                            \
        return 1;                                                                                  \
    }

int main(int argc, char **)
{
    HRESULT hr;
    CoInitializeEx(NULL, 0);
    MFStartup(MF_VERSION);
    IMFSinkWriter *w;
    OK(MFCreateSinkWriterFromURL(argc == 1 ? L"HD352.MP4" : L"MAIN.MP4", NULL, NULL, &w));
    DWORD id;
    const int W = 1920, H = 1080;
    for (int i = 0; i < 2; i++) {
        IMFMediaType *t;
        MFCreateMediaType(&t);
        t->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
        t->SetGUID(MF_MT_SUBTYPE, i ? MFVideoFormat_RGB32 : MFVideoFormat_H264);
        MFSetAttributeSize(t, MF_MT_FRAME_SIZE, W, H);
        MFSetAttributeRatio(t, MF_MT_FRAME_RATE, 24, 1);
        MFSetAttributeRatio(t, MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
        t->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
        if (!i) {
            t->SetUINT32(MF_MT_AVG_BITRATE, 4500000);
            t->SetUINT32(MF_MT_MPEG2_PROFILE, argc == 1 ? 100 : 77);
            OK(w->AddStream(t, &id));
        } else {
            OK(w->SetInputMediaType(id, t, NULL));
        }
        t->Release();
    }
    int rate = argc == 1 ? 44100 : 48000, ch = argc == 1 ? 2 : 1;
    DWORD aid;
    for (int i = 0; i < 2; i++) {
        IMFMediaType *t;
        MFCreateMediaType(&t);
        t->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
        t->SetGUID(MF_MT_SUBTYPE, i ? MFAudioFormat_PCM : MFAudioFormat_AAC);
        t->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, ch);
        t->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, rate);
        t->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
        t->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, i ? 2 * ch : 1);
        t->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, i ? rate * 2 * ch : 16000);
        if (!i) {
            OK(w->AddStream(t, &aid));
        } else {
            OK(w->SetInputMediaType(aid, t, NULL));
        }
    }
    OK(w->BeginWriting());
    int ai = 0;
    for (int i = 0; i < 96; i++) {
        while (ai * 24 <= i * 10) {
            int i = ai++;

            IMFSample *s;
            MFCreateSample(&s);
            IMFMediaBuffer *b;
            int len = rate / 10 * ch * 2;
            MFCreateMemoryBuffer(len, &b);
            BYTE *p;
            b->Lock(&p, NULL, NULL);
            for (int j = 0; j < len / 2; j++)
                ((short *)p)[j] =
                    short(8500 * sin(6.283185307 * (330 + 110 * (i / 10)) * (j / ch) / rate));
            b->Unlock();
            b->SetCurrentLength(len);
            s->AddBuffer(b);
            s->SetSampleTime(i * 1000000LL);
            s->SetSampleDuration(1000000);
            OK(w->WriteSample(aid, s));
            s->Release();
            b->Release();
        }

        IMFSample *s;
        MFCreateSample(&s);
        IMFMediaBuffer *b;
        int len = W * H * 4;
        MFCreateMemoryBuffer(len, &b);
        BYTE *p;
        b->Lock(&p, NULL, NULL);
        for (int y = 0; y < H; y++)
            for (int x = 0; x < W; x++) {
                double t = i / 24., r = hypot(x / 3. - 320, y / 3. - 180),
                       a = atan2(y / 3. - 180, x / 3. - 320), u = r - 117 - 14 * sin(a * 6 + t * 3);
                unsigned c = 0x08182c + int(18 * y / 1080.) * 0x010101;
                if (fabs(u) < 2)
                    c = 0x5ddfdb;
                if (r < 76)
                    c = 0x103860 + int(45 * (1 + cos(r * .04))) * 0x010100;
                if ((x * 7 + y * 331) % 2749 == 0)
                    c = 0xb0cfdf;
                for (int j = 0; j < 5; j++) {
                    double q = t * 1.57 + j * 1.2566;
                    if (hypot(x / 3. - 320 - cos(q) * 151, y / 3. - 180 - sin(q) * 151) < 10)
                        c = j ? 0xffb658 : 0xff6860;
                }
                if (y > 1000)
                    c = ((x + i * 5) / 5) % 2 ? 0xffffff : 0x04151c;
                if (y < 6 && x < (i + 1) * W / 96)
                    c = 0x55efcc;
                ((unsigned *)p)[y * W + x] = c;
            }
        b->Unlock();
        b->SetCurrentLength(len);
        s->AddBuffer(b);
        s->SetSampleTime(i * 10000000LL / 24);
        s->SetSampleDuration((i + 1) * 10000000LL / 24 - i * 10000000LL / 24);
        OK(w->WriteSample(id, s));
        s->Release();
        b->Release();
    }
    OK(w->Finalize());
}
