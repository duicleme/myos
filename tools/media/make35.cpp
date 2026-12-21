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

int main()
{
    HRESULT hr;
    CoInitializeEx(NULL, 0);
    MFStartup(MF_VERSION);
    IMFSinkWriter *w;
    OK(MFCreateSinkWriterFromURL(L"build/video.mp4", NULL, NULL, &w));
    DWORD id;
    const int W = 640, H = 360;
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
            t->SetUINT32(MF_MT_AVG_BITRATE, 1100000);
            t->SetUINT32(MF_MT_MPEG2_PROFILE, 66);
            OK(w->AddStream(t, &id));
        } else {
            OK(w->SetInputMediaType(id, t, NULL));
        }
        t->Release();
    }
    OK(w->BeginWriting());
    for (int i = 0; i < 96; i++) {
        IMFSample *s;
        MFCreateSample(&s);
        IMFMediaBuffer *b;
        int len = W * H * 4;
        MFCreateMemoryBuffer(len, &b);
        BYTE *p;
        b->Lock(&p, NULL, NULL);
        for (int y = 0; y < H; y++)
            for (int x = 0; x < W; x++) {
                double t = i / 24., r = hypot(x - 320, y - 180), a = atan2(y - 180, x - 320),
                       u = r - 117 - 14 * sin(a * 6 + t * 3);
                unsigned c = 0x08182c + int(18 * y / 360.) * 0x010101;
                if (fabs(u) < 2)
                    c = 0x5ddfdb;
                if (r < 76)
                    c = 0x103860 + int(45 * (1 + cos(r * .04))) * 0x010100;
                if ((x * 7 + y * 331) % 2749 == 0)
                    c = 0xb0cfdf;
                for (int j = 0; j < 5; j++) {
                    double q = t * 1.57 + j * 1.2566;
                    if (hypot(x - 320 - cos(q) * 151, y - 180 - sin(q) * 151) < 10)
                        c = j ? 0xffb658 : 0xff6860;
                }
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
