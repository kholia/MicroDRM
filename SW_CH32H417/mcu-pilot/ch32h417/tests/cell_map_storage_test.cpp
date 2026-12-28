#include "ofdmcellmapping/CellMappingTable.h"
#undef CELLMAPPINGTABLE_H__3B0BA660_CA63_4347A0D31912__INCLUDED_
#define CCellMappingTable CReferenceCellMappingTable
#include "ofdmcellmapping/CellMappingTable.h"
#undef CCellMappingTable
#include <cassert>
#include <cstdio>

int main() {
    CCellMappingTable compact;
    CReferenceCellMappingTable reference;
    unsigned configurations = 0, cells = 0;
    // Reconfigure the same objects repeatedly, including growth and shrink.
    for (int pass = 0; pass < 2; ++pass) {
        for (int mode = 0; mode < 4; ++mode) {
            for (int entry = 0; entry < 6; ++entry) {
                const int occupancy = pass == 0 ? entry : 5 - entry;
                if (mode >= 2 && occupancy != SO_3 && occupancy != SO_5)
                    continue;
                compact.MakeTable(ERobMode(mode), ESpecOcc(occupancy), 48000);
                reference.MakeTable(ERobMode(mode), ESpecOcc(occupancy), 48000);
                assert(compact.iNumCarrier == reference.iNumCarrier);
                assert(compact.iNumSymbolsPerSuperframe == reference.iNumSymbolsPerSuperframe);
                assert(compact.iNumUsefMSCCellsPerFrame == reference.iNumUsefMSCCellsPerFrame);
                assert(compact.iNumSDCCellsPerSFrame == reference.iNumSDCCellsPerSFrame);
                assert(compact.rAvPowPerSymbol == reference.rAvPowPerSymbol);
                assert(compact.rAvScatPilPow == reference.rAvScatPilPow);
                const int frame = compact.iNumSymPerFrame;
                assert(&compact.matcPilotCells[0][0] == &compact.matcPilotCells[frame][0]);
                assert(&compact.matiMapTab[frame][0] == &compact.matiMapTab[2 * frame][0]);
                assert(&compact.matiMapTab[0][0] != &compact.matiMapTab[frame][0]);
                for (int row = 0; row < compact.iNumSymbolsPerSuperframe; ++row) {
                    assert(compact.veciNumMSCSym[row] == reference.veciNumMSCSym[row]);
                    assert(compact.veciNumFACSym[row] == reference.veciNumFACSym[row]);
                    assert(compact.veciNumSDCSym[row] == reference.veciNumSDCSym[row]);
                    for (int col = 0; col < compact.iNumCarrier; ++col) {
                        assert(compact.matiMapTab[row][col] == reference.matiMapTab[row][col]);
                        assert(compact.matcPilotCells[row][col].real() == reference.matcPilotCells[row][col].real());
                        assert(compact.matcPilotCells[row][col].imag() == reference.matcPilotCells[row][col].imag());
                        ++cells;
                    }
                }
                ++configurations;
            }
        }
    }
    std::printf("Cell-map sharing: %u configurations, %u cells/pilots bit-exact (4.5--20 kHz): PASS\n", configurations, cells);
}
