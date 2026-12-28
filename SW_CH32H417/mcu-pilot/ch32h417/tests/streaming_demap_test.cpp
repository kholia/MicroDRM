#include "Parameter.h"
#include "interleaver/BlockInterleaver.h"
#include "interleaver/SymbolInterleaver.h"
#include "ofdmcellmapping/OFDMCellMapping.h"

#include <cstdio>
#include <vector>
extern "C" uint32_t dream_ch32_control_fifo_drops[2];

namespace {

class TestInterleaverTable : public CBlockInterleaver {
 public:
  void Build(CVector<uint16_t> &table, int cells) {
    table.Init(cells);
    MakeTable(table, cells, SYMB_INTERL_CONST_T_0);
  }
};

CEquSig test_cell(int frame, int symbol, int carrier) {
  const int value = frame * 97 + symbol * 31 + carrier;
  return CEquSig(_COMPLEX(static_cast<_REAL>((value % 29) - 14),
                          static_cast<_REAL>(((value / 7) % 27) - 13)),
                 static_cast<_REAL>(1 + value % 11));
}

bool same_cell(const CEquSig &left, const CEquSig &right) {
  const _COMPLEX a = left.cSig;
  const _COMPLEX b = right.cSig;
  return a.real() == b.real() && a.imag() == b.imag() &&
         static_cast<_REAL>(left.rChan) == static_cast<_REAL>(right.rChan);
}

int test_long_interleaver() {
  CParameter parameters;
  parameters.InitCellMapTable(RM_ROBUSTNESS_MODE_B, SO_3);
  parameters.SetInterleaverDepth(CParameter::SI_LONG);
  parameters.eAcquiState = AS_WITH_SIGNAL;

  const CCellMappingTable &map = parameters.CellMappingTable;
  const int frame_cells = map.iNumUsefMSCCellsPerFrame;
  CSingleBuffer<CEquSig> input(map.iNumCarrier);
  CSingleBuffer<CEquSig> streamed_output;
  CSingleBuffer<CEquSig> reference_output;
  CCyclicBuffer<CEquSig> reference_input(
      frame_cells + map.iMaxNumMSCSym);
  CCyclicBuffer<CEquSig> fac;
  CCyclicBuffer<CEquSig> sdc;
  CSymbDeinterleaver stream;
  CSymbDeinterleaver reference;
  COFDMCellDemapping demapper;
  stream.SetInitFlag();
  reference.SetInitFlag();
  demapper.SetPayloadEnabled(true);

  int outputs = 0;
  std::vector<CEquSig> expected_fac, expected_sdc;
  const uint32_t fac_drops_before = dream_ch32_control_fifo_drops[0];
  const uint32_t sdc_drops_before = dream_ch32_control_fifo_drops[1];
  for (int superframe = 0; superframe < 2; ++superframe) {
    for (int frame = 0; frame < NUM_FRAMES_IN_SUPERFRAME; ++frame) {
      parameters.iFrameIDReceiv = frame;
      const int source_frame =
          superframe * NUM_FRAMES_IN_SUPERFRAME + frame;
      for (int symbol = 0; symbol < map.iNumSymPerFrame; ++symbol) {
        CVectorEx<CEquSig> *cells = input.QueryWriteBuffer();
        cells->GetExData().iSymbolID = symbol;
        cells->GetExData().bSymbolIDHasChanged = false;
        cells->GetExData().iCurTimeCorr = 0;
        for (int carrier = 0; carrier < map.iNumCarrier; ++carrier)
          (*cells)[carrier] = test_cell(source_frame, symbol, carrier);
        input.Put(map.iNumCarrier);

        const int absolute_symbol = frame * map.iNumSymPerFrame + symbol;
        CVectorEx<CEquSig> *reference_cells =
            reference_input.QueryWriteBuffer();
        int symbol_msc = 0;
        for (int carrier = 0; carrier < map.iNumCarrier; ++carrier) {
          if (_IsFAC(map.matiMapTab[absolute_symbol][carrier]))
            expected_fac.push_back(test_cell(source_frame, symbol, carrier));
          if (_IsSDC(map.matiMapTab[absolute_symbol][carrier]))
            expected_sdc.push_back(test_cell(source_frame, symbol, carrier));
          if (_IsMSC(map.matiMapTab[absolute_symbol][carrier]) &&
              symbol_msc < map.veciNumMSCSym[absolute_symbol])
            (*reference_cells)[symbol_msc++] =
                test_cell(source_frame, symbol, carrier);
        }
        reference_input.Put(symbol_msc);

        if (!demapper.ProcessData(parameters, input, stream, streamed_output,
                                  fac, sdc))
          return 20;
        reference.ProcessData(parameters, reference_input, reference_output);
        // Hold FEC consumers for two superframes, as live audio bursts can.
        // MSC must remain bit-exact while the fixed control FIFOs stay bounded.
        if (fac.GetFillLevel() > 2 * NUM_FAC_BITS_PER_BLOCK ||
            sdc.GetFillLevel() > map.iNumSDCCellsPerSFrame)
          return 25;

        if ((streamed_output.GetFillLevel() != 0) !=
            (reference_output.GetFillLevel() != 0))
          return 21;
        if (streamed_output.GetFillLevel() != 0) {
          if (streamed_output.GetFillLevel() != frame_cells ||
              reference_output.GetFillLevel() != frame_cells)
            return 22;
          CVectorEx<CEquSig> *actual = streamed_output.Get(frame_cells);
          CVectorEx<CEquSig> *expected = reference_output.Get(frame_cells);
          for (int i = 0; i < frame_cells; ++i)
            if (!same_cell((*actual)[i], (*expected)[i]))
              return 23;
          ++outputs;
        }
      }
    }
  }
  if (outputs != 5) return 24;
  if (fac.GetFillLevel() != 2 * NUM_FAC_CELLS ||
      sdc.GetFillLevel() != map.iNumSDCCellsPerSFrame ||
      dream_ch32_control_fifo_drops[0] - fac_drops_before != 4 ||
      dream_ch32_control_fifo_drops[1] - sdc_drops_before != 1)
    return 26;
  CVectorEx<CEquSig>* recent_fac = fac.Get(2 * NUM_FAC_CELLS);
  for (int i = 0; i < 2 * NUM_FAC_CELLS; ++i)
    if (!same_cell((*recent_fac)[i],
        expected_fac[expected_fac.size() - 2 * NUM_FAC_CELLS + i])) return 27;
  CVectorEx<CEquSig>* recent_sdc = sdc.Get(map.iNumSDCCellsPerSFrame);
  for (int i = 0; i < map.iNumSDCCellsPerSFrame; ++i)
    if (!same_cell((*recent_sdc)[i],
        expected_sdc[expected_sdc.size() - map.iNumSDCCellsPerSFrame + i])) return 28;
  return 0;
}

}  // namespace

extern "C" int dream_ch32_streaming_demap_test(void) {
  CParameter parameters;
  parameters.InitCellMapTable(RM_ROBUSTNESS_MODE_B, SO_3);
  parameters.SetInterleaverDepth(CParameter::SI_SHORT);
  parameters.eAcquiState = AS_WITH_SIGNAL;

  const CCellMappingTable &map = parameters.CellMappingTable;
  const int frame_cells = map.iNumUsefMSCCellsPerFrame;
  if (frame_cells <= 0 || map.iNumCarrier <= 0 || map.iNumSymPerFrame <= 0)
    return 1;

  CVector<uint16_t> permutation;
  TestInterleaverTable().Build(permutation, frame_cells);
  CVector<CEquSig> expected[2] = {
      CVector<CEquSig>(frame_cells), CVector<CEquSig>(frame_cells)};
  CSingleBuffer<CEquSig> input;
  CSingleBuffer<CEquSig> deinterleaved;
  CCyclicBuffer<CEquSig> fac;
  CCyclicBuffer<CEquSig> sdc;
  CSymbDeinterleaver stream;
  COFDMCellDemapping demapper;
  stream.SetInitFlag();
  demapper.SetPayloadEnabled(true);

  int source_count = 0;
  int output_count = 0;
  for (int frame = 0; frame < NUM_FRAMES_IN_SUPERFRAME; ++frame) {
    parameters.iFrameIDReceiv = frame;
    for (int symbol = 0; symbol < map.iNumSymPerFrame; ++symbol) {
      input.Init(map.iNumCarrier);
      CVectorEx<CEquSig> *cells = input.QueryWriteBuffer();
      cells->GetExData().iSymbolID = symbol;
      cells->GetExData().bSymbolIDHasChanged = false;
      cells->GetExData().iCurTimeCorr = 0;
      for (int carrier = 0; carrier < map.iNumCarrier; ++carrier)
        (*cells)[carrier] = test_cell(frame, symbol, carrier);
      input.Put(map.iNumCarrier);

      const int absolute_symbol = frame * map.iNumSymPerFrame + symbol;
      int symbol_msc = 0;
      for (int carrier = 0; carrier < map.iNumCarrier; ++carrier) {
        if (_IsMSC(map.matiMapTab[absolute_symbol][carrier]) &&
            symbol_msc < map.veciNumMSCSym[absolute_symbol]) {
          const int logical_frame = source_count / frame_cells;
          const int logical_index = source_count % frame_cells;
          if (logical_frame > 0 && logical_frame <= 2)
            expected[logical_frame - 1][permutation[logical_index]] =
                test_cell(frame, symbol, carrier);
          ++source_count;
          ++symbol_msc;
        }
      }

      if (!demapper.ProcessData(parameters, input, stream, deinterleaved,
                                fac, sdc))
        return 2;
      /* Control channels are irrelevant to this test and have independent
       * frame/superframe consumers in production. */
      fac.Clear();
      sdc.Clear();

      if (deinterleaved.GetFillLevel() != 0) {
        if (output_count == 2 ||
            deinterleaved.GetFillLevel() != frame_cells)
          return 4;
        CVectorEx<CEquSig> *actual = deinterleaved.Get(frame_cells);
        for (int i = 0; i < frame_cells; ++i) {
          if (!same_cell((*actual)[i], expected[output_count][i]))
            return 5;
        }
        ++output_count;
      }
    }
  }

  if (source_count != NUM_FRAMES_IN_SUPERFRAME * frame_cells ||
      output_count != NUM_FRAMES_IN_SUPERFRAME - 1)
    return 3;

  /* A discontinuity must discard a partial frame without reallocating or
   * leaking stale cells into the next complete output. */
  stream.ResetStreaming();
  for (int i = 0; i < 17; ++i)
    if (!stream.PushStreamingCell(test_cell(7, 0, i)))
      return 6;
  stream.ResetStreaming();
  CVector<CEquSig> reset_expected(frame_cells);
  for (int i = 0; i < frame_cells; ++i) {
    const CEquSig cell = test_cell(8, i / map.iNumCarrier,
                                   i % map.iNumCarrier);
    reset_expected[permutation[i]] = cell;
    if (!stream.PushStreamingCell(cell))
      return 6;
  }
  CExtendedVecData reset_metadata;
  reset_metadata.iSymbolID = 0;
  reset_metadata.bSymbolIDHasChanged = true;
  reset_metadata.iCurTimeCorr = 0;
  stream.FinishStreamingSymbol(reset_metadata, deinterleaved);
  if (deinterleaved.GetFillLevel() != frame_cells)
    return 7;
  CVectorEx<CEquSig> *reset_actual = deinterleaved.Get(frame_cells);
  for (int i = 0; i < frame_cells; ++i) {
    if (!same_cell((*reset_actual)[i], reset_expected[i]))
      return 8;
  }

  const int long_test = test_long_interleaver();
  if (long_test != 0)
    return long_test;

  std::printf(
      "streaming-demap-test: PASS carriers=%d frame-cells=%d "
      "max-symbol-cells=%d depths=short,long control-fifo=bounded,frame-aligned\n",
      map.iNumCarrier, frame_cells, map.iMaxNumMSCSym);
  return 0;
}

#ifdef DREAM_CONTROL_FIFO_TEST_MAIN
int main() { return dream_ch32_streaming_demap_test(); }
#endif
