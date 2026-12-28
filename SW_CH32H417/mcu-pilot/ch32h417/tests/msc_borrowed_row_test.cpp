#include "DrmReceiver.h"
#include <cassert>
#include <cstdio>
#include <vector>

namespace {
unsigned blocked_channel, readiness_calls[3];

class TestReceiver : public CDRMReceiver {
public:
    void configure() {
        assert(ConfigureExternalEqualized(RM_ROBUSTNESS_MODE_B, SO_3));
        Parameters.eMSCCodingScheme = CS_3_SM;
        Parameters.eSDCCodingScheme = CS_1_SM;
        Parameters.Stream[0].iLenPartB = 4;
        Parameters.eAcquiState = AS_WITH_SIGNAL;
        OFDMCellDemapping.SetPayloadEnabled(true);
        FACMLCDecoder.SetInitFlag();
        SDCMLCDecoder.SetInitFlag();
    }
    void publish(std::vector<CEquSig>& row) {
        DeintlBuf.AttachBlock(row.data(), int(row.size()));
        DeintlBuf.Put(int(row.size()));
    }
    unsigned pending() { return DeintlBuf.GetFillLevel(); }
    unsigned pending_audio() { return MSCUseBuf[0].GetFillLevel(); }
    void publish_fac() {
        FACCarDemapBuf.Init(NUM_FAC_CELLS);
        CVectorEx<CEquSig>* cells = FACCarDemapBuf.QueryWriteBuffer();
        for (int i = 0; i < NUM_FAC_CELLS; ++i)
            (*cells)[i] = CEquSig(_COMPLEX(1, 1), 1);
        FACCarDemapBuf.Put(NUM_FAC_CELLS);
    }
    unsigned pending_fac() { return FACCarDemapBuf.GetFillLevel(); }
    bool decode() {
        bool enough = false, frame = false;
        DecodeDRM(enough, frame);
        return enough;
    }
};
}

extern "C" int dream_ch32_fec_ready(unsigned channel) {
    assert(channel < 3);
    ++readiness_calls[channel];
    return channel != blocked_channel;
}

int main() {
    {
        blocked_channel = 0;
        TestReceiver receiver;
        receiver.configure();
        receiver.publish_fac();
        assert(receiver.decode());
        assert(receiver.pending_fac() == 0);
    }
    for (blocked_channel = 0; blocked_channel < 3; ++blocked_channel) {
        TestReceiver receiver;
        receiver.configure();
        // An empty pipeline must retain its ordinary backlog deferral.
        assert(!receiver.decode());
        assert(readiness_calls[blocked_channel] != 0);
        const int count = receiver.GetParameters()->CellMappingTable.iNumUsefMSCCellsPerFrame;
        std::vector<CEquSig> row(count, CEquSig(_COMPLEX(1, 1), 1));
        // Publish the same borrowed full-row view as FinishStreamingSymbol.
        // Exercise the actual receiver and FEC decoder with each earlier
        // scheduling gate refusing work, then require synchronous consumption.
        receiver.publish(row);
        assert(receiver.pending() == unsigned(count));
        assert(receiver.decode());
        assert(receiver.pending() == 0);
        assert(receiver.pending_audio() == 32);
        receiver.publish(row);
        assert(receiver.decode());
        assert(receiver.pending() == 0);
        assert(receiver.pending_audio() == 32);
    }
    std::puts("FAC deadline and MSC borrowed rows through all three backlog gates: PASS");
}
