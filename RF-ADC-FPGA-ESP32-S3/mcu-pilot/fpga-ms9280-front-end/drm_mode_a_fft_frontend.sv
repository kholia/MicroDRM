/* Autonomous 24-ksps Mode-A timing acquisition plus normalized 576 FFT.
 *
 * Zero-IF IQ is first translated with the deterministic receive convention
 * used by Dream's CS_IQ_POS_ZERO_DIRECT input: an eight-sample Q15 rotator,
 * real projection and 50-sample alignment delay.  Matching this convention
 * makes the FPGA boundary reproducible without the legacy floating Hilbert
 * filter.  The public occupancy-2 stream is k=-102..+102, i.e. contiguous
 * FFT bins 42..246.
 */
module drm_mode_a_fft_frontend #(
    /* Bin 144 is Dream's 6-kHz virtual IF.  The default assumes that the
       ADC/DDC has centered the station before the +3-kHz projection. */
    parameter integer CARRIER_FIRST_BIN = 42,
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
    logic signed [15:0] useful_i, useful_q;
    logic useful_valid, useful_ready, useful_first, useful_last;
    logic [31:0] framer_sequence;
    logic [31:0] feeding_sequence;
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
        .symbol_sequence(framer_sequence), .locked(timing_locked),
        .locked_end_phase(timing_end_phase), .stable_epochs(), .lock_lost());

    logic signed [15:0] fft_i, fft_q;
    logic [9:0] fft_bin;
    logic fft_valid, fft_ready, fft_done;
    logic [1:0] buffered_frames;
    drm_fft576_pingpong fft (
        .clk(clk), .reset_n(reset_n),
        .in_i(useful_i), .in_q(useful_q),
        .in_valid(useful_valid), .in_ready(useful_ready),
        .out_i(fft_i), .out_q(fft_q), .out_bin(fft_bin),
        .out_valid(fft_valid), .out_ready(fft_ready),
        .frame_done(fft_done), .buffered_frames(buffered_frames));

    logic signed [31:0] spectrum_mem [0:575];
    logic [9:0] spectrum_raddr;
    logic signed [31:0] spectrum_rdata;
    logic spectrum_full;
    logic [8:0] emit_index;
    logic [31:0] completed_sequence;
    typedef enum logic [1:0] {EMIT_IDLE, EMIT_ISSUE, EMIT_LATCH, EMIT_VALID}
        emit_state_t;
    emit_state_t emit_state;

    wire [9:0] selected_bin = CARRIER_FIRST_BIN + emit_index;
    assign fft_ready = !spectrum_full;

    always_ff @(posedge clk) begin
        if (fft_valid && fft_ready)
            spectrum_mem[fft_bin] <= {fft_i, fft_q};
        spectrum_rdata <= spectrum_mem[spectrum_raddr];
    end

    always_ff @(posedge clk or negedge reset_n) begin
        if (!reset_n) begin
            feeding_sequence <= 0;
            completed_sequence <= 0;
            spectrum_raddr <= 0;
            spectrum_full <= 0;
            emit_index <= 0;
            emit_state <= EMIT_IDLE;
            carrier_i <= 0; carrier_q <= 0;
            carrier_index <= 0; carrier_k <= 0;
            symbol_sequence <= 0;
            carrier_valid <= 0; carrier_first <= 0; carrier_last <= 0;
            overflow <= 0;
        end else begin
            if (useful_valid && useful_ready && useful_first)
                feeding_sequence <= framer_sequence;

            if (fft_done) begin
                if (spectrum_full)
                    overflow <= 1;
                else begin
                    spectrum_full <= 1;
                    completed_sequence <= feeding_sequence;
                end
            end

            case (emit_state)
                EMIT_IDLE: begin
                    carrier_valid <= 0;
                    if (spectrum_full) begin
                        emit_index <= 0;
                        spectrum_raddr <= CARRIER_FIRST_BIN;
                        emit_state <= EMIT_ISSUE;
                    end
                end
                EMIT_ISSUE: emit_state <= EMIT_LATCH;
                EMIT_LATCH: begin
                    carrier_i <= spectrum_rdata[31:16];
                    carrier_q <= spectrum_rdata[15:0];
                    carrier_index <= emit_index;
                    carrier_k <= $signed({1'b0, emit_index}) - 10'sd102;
                    symbol_sequence <= completed_sequence;
                    carrier_first <= emit_index == 0;
                    carrier_last <= emit_index == 9'd204;
                    carrier_valid <= 1;
                    emit_state <= EMIT_VALID;
                end
                EMIT_VALID: if (carrier_valid && carrier_ready) begin
                    carrier_valid <= 0;
                    if (emit_index == 9'd204) begin
                        spectrum_full <= 0;
                        emit_state <= EMIT_IDLE;
                    end else begin
                        emit_index <= emit_index + 1'b1;
                        spectrum_raddr <= CARRIER_FIRST_BIN + 1 + emit_index;
                        emit_state <= EMIT_ISSUE;
                    end
                end
                default: emit_state <= EMIT_IDLE;
            endcase
        end
    end
endmodule
