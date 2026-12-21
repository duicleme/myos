/* EXHIBIT A.

"Copyright (c) 1995-2002 RealNetworks, Inc. and/or its licensors. All Rights Reserved.

The contents of this file, and the files included with this file, are subject to the current version of the RealNetworks Public Source License Version 1.0 (the "RPSL") available at https://www.helixcommunity.org/content/rpsl unless you have licensed the file under the RealNetworks Community Source License Version 1.0 (the "RCSL") available at https://www.helixcommunity.org/content/rcsl, in which case the RCSL will apply. You may also obtain the license terms directly from RealNetworks. You may not use this file except in compliance with the RPSL or, if you have a valid RCSL with RealNetworks applicable to this file, the RCSL. Please see the applicable RPSL or RCSL for the rights, obligations and limitations governing use of the contents of the file.

This file is part of the Helix DNA Technology. RealNetworks is the developer of the Original code and owns the copyrights in the portions it created.

This file, and the files included with this file, is distributed and made available on an 'AS IS' basis, WITHOUT WARRANTY OF ANY KIND, EITHER EXPRESS OR IMPLIED, AND REALNETWORKS HEREBY DISCLAIMS ALL SUCH WARRANTIES, INCLUDING WITHOUT LIMITATION, ANY WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE, QUIET ENJOYMENT OR NON-INFRINGEMENT.

Contributor(s): MyOS, 2026-12-20. x64, bounded workspace and bit cache adaptations.

Technology Compatibility Kit Test Suite(s) Location (if licensed under the RCSL):

________________________________"

*/
#include "port.h"
#undef malloc
#undef free
static __declspec(align(16)) unsigned char arena[262144];
static size_t top;
static void *take(size_t n){
 n=(n+15)&~(size_t)15;
 if(n>sizeof(arena)-top)return NULL;
 top+=n;return arena+top-n;
}
#define malloc take
#define free(x) ((void)0)
#define CLIP_2N_SHIFT(y, n) {                   \
        int sign = (y) >> 31;                   \
        if (sign != (y) >> (30 - (n)))  {       \
            (y) = sign ^ (0x3fffffff);          \
        } else {                                \
            (y) = (y) << (n);                   \
        }                                       \
    }
// Reverse byte order (16 bit)
static inline unsigned int REV16(unsigned int value)
{
	return ((value>>8) | (value<<8));
}
// Reverse byte order (32 bit)
static inline unsigned int REV32(unsigned int n)
{
	return ((n>>24)&0xff) |	// move byte 3 to byte 0
		((n<<8)&0xff0000) |	// move byte 1 to byte 2
		((n>>8)&0xff00) |	// move byte 2 to byte 1
		((n<<24)&0xff000000);	// byte 0 to byte 3
}

#include "uaac.h"
static HAACDecoder decoder;
void AacEnd(void){if(decoder)AACFreeDecoder(decoder);decoder=0;}
int AacBegin(int rate,int channels){
 AacEnd();top=0;AACFrameInfo f={0};f.nChans=channels;f.sampRateCore=rate;f.profile=AAC_PROFILE_LC;
 decoder=AACInitDecoder();return decoder&&!AACSetRawBlockParams(decoder,0,&f);
}
int AacRead(unsigned char*p,int bytes,short*out,int channels,int rate){
 AACFrameInfo f={0};
 if(!decoder||AACDecode(decoder,&p,&bytes,out))return 0;
 AACGetLastFrameInfo(decoder,&f);
 return f.nChans==channels&&f.sampRateOut==rate&&f.outputSamps==1024*channels;
}
