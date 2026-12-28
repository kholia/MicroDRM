#include "DrmReceiver.h"
#include "dream_ch32_allocator.h"
#include "dream_ch32_native_profile.h"
#include <cstdio>
#include <cstdlib>

namespace {
alignas(16) unsigned char arena[2 * 1024 * 1024];
void usage(const char* stage) {
    dream_ch32_allocator_stats stats{};
    dream_ch32_allocator_get_stats(&stats);
    std::printf("SHAPE stage=%s current=%zu peak=%zu largest=%zu failures=%zu integrity=%u\n",
        stage, stats.primary_current_bytes, stats.primary_peak_bytes,
        stats.primary_largest_free_block, stats.failed_allocations,
        dream_ch32_allocator_validate());
    std::fflush(stdout);
}
class ShapeReceiver : public CDRMReceiver {
public:
    void measure(ESpecOcc occupancy) {
        Parameters.InitCellMapTable(RM_ROBUSTNESS_MODE_B, occupancy);
        Parameters.eMSCCodingScheme = CS_2_SM;
        Parameters.eSDCCodingScheme = CS_1_SM;
        Parameters.eSymbolInterlMode = CParameter::SI_LONG;
        Parameters.eAcquiState = AS_WITH_SIGNAL;
        Parameters.Stream[0].iLenPartB = 304;
        SetFreqInt(FWIENER);
        SetTimeInt(TWIENER);
        std::printf("SHAPE receiver_object=%zu occupancy=%d\n", sizeof(*this), int(occupancy));
        usage("parameters");
        ChannelEstimation.Init(Parameters, ChanEstBuf);
        usage("wiener");
        SymbDeinterleaver.Init(Parameters);
        usage("symbol-interleaver");
        FACMLCDecoder.Init(Parameters);
        SDCMLCDecoder.Init(Parameters);
        usage("fac-sdc");
        MSCMLCDecoder.SetNumIterations(0);
        MSCMLCDecoder.Init(Parameters);
        usage("msc-fec");
        MSCDemultiplexer.Init(Parameters, MSCUseBuf);
        usage("demux");
        std::printf("SHAPE carriers=%d cells_per_frame=%d decoded_bits=%d\n",
            Parameters.CellMappingTable.iNumCarrier,
            Parameters.CellMappingTable.iNumUsefMSCCellsPerFrame,
            Parameters.iNumDecodedBitsMSC);
    }
};
}
int main(int argc, char** argv) {
    if (argc != 2) return 2;
    dream_ch32_native_profile_init(arena, sizeof(arena));
    dream_ch32_native_profile_enable();
    { ShapeReceiver receiver; receiver.measure(ESpecOcc(std::atoi(argv[1]))); }
    usage("destroyed");
    dream_ch32_native_profile_disable();
}
