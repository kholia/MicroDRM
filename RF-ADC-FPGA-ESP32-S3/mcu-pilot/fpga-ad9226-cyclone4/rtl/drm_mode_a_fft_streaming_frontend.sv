/* EP4CE6 area profile of the autonomous Mode-A FFT front end.
 *
 * The generic front end stores all 576 FFT results before replaying the 205
 * useful carriers.  DFT1 already has a complete-symbol RAM, so that buffer is
 * redundant on Cyclone IV.  The serialized FFT emits bins in ascending order;
 * this adapter forwards bins 42..246 directly and consumes all other bins.
 */
module drm_mode_a_fft_streaming_frontend #(
    parameter integer CARRIER_FIRST_BIN = 42,
    parameter integer CARRIER_COUNT = 205,
    parameter integer FFT_WINDOW_ADVANCE = 16
) (
    input  logic               clk,
    input  logic               reset_n,
    input  logic signed [15:0] iq_i,
    input  logic signed [15:0] iq_q,
    input  logic               iq_valid,
    output logic               iq_ready,
    output logic signed [15:0] carrier_i,
    output logic signed [15:0] carrier_q,
    output logic        [8:0]  carrier_index,
    output logic signed [9:0]  carrier_k,
    output logic        [31:0] symbol_sequence,
    output logic               carrier_valid,
    input  logic               carrier_ready,
    output logic               carrier_first,
    output logic               carrier_last,
    output logic               timing_locked,
    output logic        [9:0]  timing_end_phase,
    output logic               overflow
);
    localparam integer CARRIER_LAST_BIN =
        CARRIER_FIRST_BIN + CARRIER_COUNT - 1;

    logic signed [15:0] useful_i, useful_q;
    logic useful_valid, useful_ready, useful_first, useful_last;
    logic signed [15:0] virtual_if_i;
    logic virtual_if_valid;
    logic framer_ready;

    drm_iq_zero_if_hilbert_q15 iq_projector (
        .clk(clk), .reset_n(reset_n), .iq_i(iq_i), .iq_q(iq_q),
        .in_valid(iq_valid), .in_ready(iq_ready),
        .real_if(virtual_if_i), .out_valid(virtual_if_valid),
        .out_ready(framer_ready), .clipped());

    drm_mode_a_cp_framer #(.FFT_WINDOW_ADVANCE(FFT_WINDOW_ADVANCE)) framer (
        .clk(clk), .reset_n(reset_n),
        .in_i(virtual_if_i), .in_q(16'sd0),
        .in_valid(virtual_if_valid), .in_ready(framer_ready),
        .out_i(useful_i), .out_q(useful_q),
        .out_valid(useful_valid), .out_ready(useful_ready),
        .out_first(useful_first), .out_last(useful_last),
        .symbol_sequence(), .locked(timing_locked),
        .locked_end_phase(timing_end_phase), .stable_epochs(), .lock_lost());

    logic signed [15:0] fft_i, fft_q;
    logic [9:0] fft_bin;
    logic fft_valid, fft_ready, fft_done;
    logic [1:0] buffered_frames;
    logic [31:0] output_sequence;

    drm_fft576_pingpong fft (
        .clk(clk), .reset_n(reset_n),
        .in_i(useful_i), .in_q(useful_q),
        .in_valid(useful_valid), .in_ready(useful_ready),
        .out_i(fft_i), .out_q(fft_q), .out_bin(fft_bin),
        .out_valid(fft_valid), .out_ready(fft_ready),
        .frame_done(fft_done), .buffered_frames(buffered_frames));

    wire selected = fft_bin >= CARRIER_FIRST_BIN &&
                    fft_bin <= CARRIER_LAST_BIN;
    assign fft_ready = !selected || carrier_ready;
    assign carrier_i = fft_i;
    assign carrier_q = fft_q;
    assign carrier_index = fft_bin - CARRIER_FIRST_BIN;
    assign carrier_k = $signed({1'b0, carrier_index}) - 10'sd102;
    assign symbol_sequence = output_sequence;
    assign carrier_valid = fft_valid && selected;
    assign carrier_first = fft_bin == CARRIER_FIRST_BIN;
    assign carrier_last = fft_bin == CARRIER_LAST_BIN;

    /* Backpressure is lossless throughout this pipeline.  A full two-bank
       capture buffer throttles the framer, so occupancy is not an overflow. */
    assign overflow = 1'b0;

    always_ff @(posedge clk or negedge reset_n) begin
        if (!reset_n)
            output_sequence <= 0;
        else if (fft_done)
            output_sequence <= output_sequence + 1'b1;
    end
endmodule
