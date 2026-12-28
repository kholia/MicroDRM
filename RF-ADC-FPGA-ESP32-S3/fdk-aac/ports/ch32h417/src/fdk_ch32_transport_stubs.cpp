/* CH32H417 appliance profile: only TT_DRM and TT_MP4_RAW are accepted. */
#include "../../../libMpegTPDec/src/tpdec_adif.h"
#include "../../../libMpegTPDec/src/tpdec_adts.h"
#include "../../../libMpegTPDec/src/tpdec_latm.h"

TRANSPORTDEC_ERROR adifRead_DecodeHeader(CAdifHeader *, CProgramConfig *,
                                         HANDLE_FDK_BITSTREAM) {
  return TRANSPORTDEC_UNSUPPORTED_FORMAT;
}

void adtsRead_CrcInit(HANDLE_ADTS) {}
int adtsRead_CrcStartReg(HANDLE_ADTS, HANDLE_FDK_BITSTREAM, int) { return -1; }
void adtsRead_CrcEndReg(HANDLE_ADTS, HANDLE_FDK_BITSTREAM, int) {}
TRANSPORTDEC_ERROR adtsRead_CrcCheck(HANDLE_ADTS) {
  return TRANSPORTDEC_UNSUPPORTED_FORMAT;
}
TRANSPORTDEC_ERROR adtsRead_DecodeHeader(HANDLE_ADTS,
                                         CSAudioSpecificConfig *,
                                         HANDLE_FDK_BITSTREAM, const INT) {
  return TRANSPORTDEC_UNSUPPORTED_FORMAT;
}
int adtsRead_GetRawDataBlockLength(HANDLE_ADTS, INT) { return -1; }

TRANSPORTDEC_ERROR CLatmDemux_Read(HANDLE_FDK_BITSTREAM, CLatmDemux *,
                                   TRANSPORT_TYPE, CSTpCallBacks *,
                                   CSAudioSpecificConfig *, int *, const INT) {
  return TRANSPORTDEC_UNSUPPORTED_FORMAT;
}
TRANSPORTDEC_ERROR CLatmDemux_ReadStreamMuxConfig(
    HANDLE_FDK_BITSTREAM, CLatmDemux *, CSTpCallBacks *,
    CSAudioSpecificConfig *, int *, UCHAR, UCHAR) {
  return TRANSPORTDEC_UNSUPPORTED_FORMAT;
}
TRANSPORTDEC_ERROR CLatmDemux_ReadPayloadLengthInfo(HANDLE_FDK_BITSTREAM,
                                                    CLatmDemux *) {
  return TRANSPORTDEC_UNSUPPORTED_FORMAT;
}
UINT CLatmDemux_GetFrameLengthInBits(CLatmDemux *, const UINT, const UINT) {
  return 0;
}
UINT CLatmDemux_GetOtherDataPresentFlag(CLatmDemux *) { return 0; }
UINT CLatmDemux_GetOtherDataLength(CLatmDemux *) { return 0; }
UINT CLatmDemux_GetNrOfSubFrames(CLatmDemux *) { return 0; }
UINT CLatmDemux_GetNrOfLayers(CLatmDemux *, const UINT) { return 0; }
