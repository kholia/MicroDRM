/* Buffering adapter from autonomous Mode-A FFT carriers to FPGA-master SPI.
 * The DFT1 frame is: common 16-byte header, 205 big-endian Q15 complex
 * carriers, then CRC16/CCITT-FALSE.  Mode=0, occupancy=2, symbol=-1 tells
 * Dream on the S3 to retain its pilot/frame synchronization stage.
 */
module drm_mode_a_fft_spi_link #(
    /* Suppress acquisition transients that can create a persistent false
       pilot lock downstream.  108 Mode-A symbols is 2.88 seconds at startup. */
    parameter integer WARMUP_FRAMES = 108
) (
    input  logic               clk,
    input  logic               reset_n,
    input  logic signed [15:0] carrier_i,
    input  logic signed [15:0] carrier_q,
    input  logic        [8:0]  carrier_index,
    input  logic        [31:0] symbol_sequence,
    input  logic               carrier_valid,
    output logic               carrier_ready,
    input  logic               carrier_first,
    input  logic               carrier_last,
    output logic               spi_clk,
    output logic               spi_data,
    output logic               spi_cs_n,
    output logic               frame_done,
    output logic               format_error
);
    typedef enum logic [1:0] {
        WAIT_FIRST, DISCARD_CELLS, SEND_CONFIG, SEND_CELLS
    } state_t;
    state_t state;
    logic signed [15:0] held_i, held_q;
    logic [31:0] held_sequence;
    logic held_valid;
    logic [15:0] warmup_remaining;
    logic frame_ready, cell_ready, tx_error;
    wire frame_valid = state == SEND_CONFIG;
    wire cell_valid = state == SEND_CELLS &&
                      (held_valid || carrier_valid);
    wire signed [15:0] cell_i = held_valid ? held_i : carrier_i;
    wire signed [15:0] cell_q = held_valid ? held_q : carrier_q;

    assign carrier_ready = state == WAIT_FIRST
        ? (warmup_remaining != 0 || frame_ready)
        : state == DISCARD_CELLS
        ? 1'b1
        : state == SEND_CELLS && !held_valid && cell_ready;

    drm_equalized_spi_tx #(
        .DIVIDER(4), .CELL_BYTES(4),
        .MAGIC_BYTE_1(8'h46), .MAGIC_BYTE_2(8'h54), .MAGIC_BYTE_3(8'h31),
        .FORMAT_FLAGS(8'h01)
    ) transport (
        .clk(clk), .reset_n(reset_n),
        .frame_valid(frame_valid), .frame_ready(frame_ready),
        .frame_sequence(held_sequence), .frame_cell_count(9'd205),
        .frame_robustness_mode(2'd0), .frame_spectrum_occupancy(3'd2),
        /* The field is an incremental sample-slip indication.  The fixed
           CP-safe FFT advance must not be accumulated by Dream. */
        .frame_symbol_id(8'sd0),
        .cell_i_q8(cell_i), .cell_q_q8(cell_q), .cell_channel_q8(16'd0),
        .cell_valid(cell_valid), .cell_ready(cell_ready),
        .spi_clk(spi_clk), .spi_data(spi_data), .spi_cs_n(spi_cs_n),
        .frame_done(frame_done), .format_error(tx_error));

    always_ff @(posedge clk or negedge reset_n) begin
        if (!reset_n) begin
            state <= WAIT_FIRST;
            held_i <= 0; held_q <= 0; held_sequence <= 0;
            held_valid <= 0;
            warmup_remaining <= WARMUP_FRAMES;
            format_error <= 0;
        end else begin
            if (state == WAIT_FIRST && carrier_valid && carrier_ready) begin
                if (!carrier_first || carrier_index != 0)
                    format_error <= 1;
                if (warmup_remaining != 0) begin
                    warmup_remaining <= warmup_remaining - 1'b1;
                    state <= DISCARD_CELLS;
                end else begin
                    held_i <= carrier_i;
                    held_q <= carrier_q;
                    held_sequence <= symbol_sequence;
                    held_valid <= 1;
                    state <= SEND_CONFIG;
                end
            end
            if (state == DISCARD_CELLS && carrier_valid && carrier_ready &&
                carrier_last) begin
                if (carrier_index != 9'd204)
                    format_error <= 1;
                state <= WAIT_FIRST;
            end
            if (state == SEND_CONFIG && frame_valid && frame_ready)
                state <= SEND_CELLS;
            if (state == SEND_CELLS && cell_valid && cell_ready) begin
                if (held_valid)
                    held_valid <= 0;
                else if (carrier_last) begin
                    if (carrier_index != 9'd204)
                        format_error <= 1;
                    state <= WAIT_FIRST;
                end
            end
            if (tx_error)
                format_error <= 1;
        end
    end
endmodule
