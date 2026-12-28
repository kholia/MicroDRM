/*
 * Scheduled fixed-point DRM channel/equalizer data plane.
 *
 * Dream estimates the channel from the current time-interpolated pilots but
 * equalizes the oldest row of its FFT history.  Keeping the received carrier
 * vector in a dedicated RAM is therefore part of the numerical contract, not
 * merely buffering.  This wrapper joins the verified Wiener FIR and one-tap
 * equalizer with ready/valid flow control and emits one compact Q8 cell at a
 * time.  Acquisition, time-pilot interpolation and adaptive coefficient
 * generation remain control-plane inputs to this block.
 */
module drm_equalized_pipeline (
    input  logic               clk,
    input  logic               reset_n,

    input  logic               cfg_valid,
    output logic               cfg_ready,
    input  logic        [31:0] cfg_sequence,
    input  logic        [8:0]  cfg_carrier_count,
    input  logic        [7:0]  cfg_pilot_count,
    input  logic        [3:0]  cfg_tap_count,
    input  logic        [1:0]  cfg_robustness_mode,
    input  logic        [2:0]  cfg_spectrum_occupancy,
    input  logic signed [7:0]  cfg_symbol_id,

    input  logic signed [15:0] coeff_i,
    input  logic signed [15:0] coeff_q,
    input  logic               coeff_valid,
    output logic               coeff_ready,
    input  logic               coeff_last,

    input  logic signed [17:0] pilot_i_q7,
    input  logic signed [17:0] pilot_q_q7,
    input  logic               pilot_valid,
    output logic               pilot_ready,
    input  logic               pilot_last,

    input  logic signed [15:0] received_i,
    input  logic signed [15:0] received_q,
    input  logic               received_valid,
    output logic               received_ready,
    input  logic               received_last,

    input  logic               start,
    output logic               start_ready,

    output logic signed [15:0] signal_i_q8,
    output logic signed [15:0] signal_q_q8,
    output logic        [15:0] channel_mag_q8,
    output logic        [8:0]  out_carrier,
    output logic        [31:0] out_sequence,
    output logic        [1:0]  out_robustness_mode,
    output logic        [2:0]  out_spectrum_occupancy,
    output logic signed [7:0]  out_symbol_id,
    output logic               out_valid,
    input  logic               out_ready,
    output logic               frame_done,
    output logic               format_error,
    /* Verification tap at the history-RAM/equalizer join. */
    output logic signed [15:0] debug_received_i,
    output logic signed [15:0] debug_received_q,
    output logic        [8:0]  debug_received_carrier,
    output logic               debug_received_valid
);
    logic signed [31:0] received_mem [0:511];
    logic        [8:0]  received_waddr;
    logic signed [31:0] received_rdata;
    logic               received_loaded;

    logic [31:0] frame_sequence;
    logic [8:0] carrier_count;
    logic [1:0] robustness_mode;
    logic [2:0] spectrum_occupancy;
    logic signed [7:0] symbol_id;

    logic w_cfg_valid, w_cfg_ready;
    logic w_start, w_start_ready;
    logic signed [15:0] w_i, w_q;
    logic signed [17:0] w_i_q7, w_q_q7;
    logic [8:0] w_carrier;
    logic w_valid, w_ready, w_done, w_error;

    logic signed [17:0] pending_h_i_q7, pending_h_q_q7;
    logic [8:0] pending_carrier;
    logic e_in_valid, e_in_ready;
    logic e_zero_channel;
    logic running;

    typedef enum logic {JOIN_WAIT, JOIN_EQUALIZE} join_state_t;
    join_state_t join_state;

    assign cfg_ready = w_cfg_ready && !running;
    assign w_cfg_valid = cfg_valid && cfg_ready;
    assign received_ready = !running && !received_loaded &&
                            received_waddr < carrier_count;
    assign start_ready = w_start_ready && received_loaded && !running;
    assign w_start = start && start_ready;

    /* Do not release the Wiener output until the iterative equalizer is idle.
       Otherwise its carrier counter advances while the synchronous history
       RAM is still waiting behind the previous quotient. */
    assign w_ready = running && join_state == JOIN_WAIT && e_in_ready;
    assign e_in_valid = running && join_state == JOIN_EQUALIZE;
    assign debug_received_i = received_rdata[31:16];
    assign debug_received_q = received_rdata[15:0];
    assign debug_received_carrier = pending_carrier;
    assign debug_received_valid = e_in_valid && e_in_ready;

    assign out_sequence = frame_sequence;
    assign out_robustness_mode = robustness_mode;
    assign out_spectrum_occupancy = spectrum_occupancy;
    assign out_symbol_id = symbol_id;

    /* Canonical synchronous-read/simple-dual-port template for one M9K row. */
    always_ff @(posedge clk) begin
        if (received_valid && received_ready)
            received_mem[received_waddr] <= {received_i, received_q};
        received_rdata <= received_mem[w_carrier];
    end

    drm_channel_wiener_fir_q15 wiener (
        .clk(clk), .reset_n(reset_n),
        .cfg_valid(w_cfg_valid), .cfg_ready(w_cfg_ready),
        .cfg_carrier_count(cfg_carrier_count),
        .cfg_pilot_count(cfg_pilot_count), .cfg_tap_count(cfg_tap_count),
        .coeff_i(coeff_i), .coeff_q(coeff_q),
        .coeff_valid(coeff_valid), .coeff_ready(coeff_ready),
        .coeff_last(coeff_last),
        .pilot_i_q7(pilot_i_q7), .pilot_q_q7(pilot_q_q7),
        .pilot_valid(pilot_valid), .pilot_ready(pilot_ready),
        .pilot_last(pilot_last),
        .start(w_start), .start_ready(w_start_ready),
        .out_i(w_i), .out_q(w_q),
        .out_i_q7(w_i_q7), .out_q_q7(w_q_q7),
        .out_carrier(w_carrier), .out_valid(w_valid), .out_ready(w_ready),
        .frame_done(w_done), .format_error(w_error));

    drm_equalizer_q8 equalizer (
        .clk(clk), .reset_n(reset_n),
        .received_i(received_rdata[31:16]),
        .received_q(received_rdata[15:0]),
        .channel_i_q7(pending_h_i_q7),
        .channel_q_q7(pending_h_q_q7),
        .carrier(pending_carrier),
        .in_valid(e_in_valid), .in_ready(e_in_ready),
        .signal_i_q8(signal_i_q8), .signal_q_q8(signal_q_q8),
        .channel_mag_q8(channel_mag_q8), .out_carrier(out_carrier),
        .out_valid(out_valid), .out_ready(out_ready),
        .zero_channel(e_zero_channel));

    always_ff @(posedge clk or negedge reset_n) begin
        if (!reset_n) begin
            received_waddr <= 0;
            received_loaded <= 0;
            frame_sequence <= 0;
            carrier_count <= 0;
            robustness_mode <= 0;
            spectrum_occupancy <= 0;
            symbol_id <= 0;
            pending_h_i_q7 <= 0;
            pending_h_q_q7 <= 0;
            pending_carrier <= 0;
            join_state <= JOIN_WAIT;
            running <= 0;
            frame_done <= 0;
            format_error <= 0;
        end else begin
            frame_done <= 0;
            if (cfg_valid && cfg_ready) begin
                frame_sequence <= cfg_sequence;
                carrier_count <= cfg_carrier_count;
                robustness_mode <= cfg_robustness_mode;
                spectrum_occupancy <= cfg_spectrum_occupancy;
                symbol_id <= cfg_symbol_id;
                received_waddr <= 0;
                received_loaded <= 0;
                format_error <= cfg_carrier_count == 0;
            end
            if (received_valid && received_ready) begin
                if (received_last) begin
                    received_loaded <= 1;
                    if (received_waddr + 1'b1 != carrier_count)
                        format_error <= 1;
                end
                received_waddr <= received_waddr + 1'b1;
            end
            if (w_start) begin
                running <= 1;
                join_state <= JOIN_WAIT;
            end
            case (join_state)
                JOIN_WAIT: if (w_valid && w_ready) begin
                    pending_h_i_q7 <= w_i_q7;
                    pending_h_q_q7 <= w_q_q7;
                    pending_carrier <= w_carrier;
                    /* The synchronous RAM samples w_carrier on this same
                       edge; its data is valid throughout JOIN_EQUALIZE. */
                    join_state <= JOIN_EQUALIZE;
                end
                JOIN_EQUALIZE: if (e_in_valid && e_in_ready)
                    join_state <= JOIN_WAIT;
                default: join_state <= JOIN_WAIT;
            endcase
            if (out_valid && out_ready && out_carrier + 1'b1 == carrier_count) begin
                frame_done <= 1;
                running <= 0;
                received_loaded <= 0;
                join_state <= JOIN_WAIT;
            end
            if (w_error)
                format_error <= 1;
        end
    end
endmodule
