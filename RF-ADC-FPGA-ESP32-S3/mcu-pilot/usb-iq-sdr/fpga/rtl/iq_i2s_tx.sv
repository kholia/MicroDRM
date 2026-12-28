/*
 * Continuous 16-bit stereo/MSB-justified I2S transmitter.
 *
 * The 30 MHz fabric clock and 48 ksample/s sample cadence have an exact
 * ratio of 625.  A fractional edge accumulator emits 64 BCLK edges per
 * sample, hence 32 data bits and an average 1.536 MHz bit clock without
 * requiring another PLL output.
 *
 * Slot 0 (WS=0) is I, slot 1 (WS=1) is Q.  Data changes on BCLK falling
 * edges and is sampled by the receiver on rising edges.
 */
module iq_i2s_tx #(
    parameter integer CLOCKS_PER_FRAME = 625,
    parameter integer EDGES_PER_FRAME = 64
) (
    input  wire               clk,
    input  wire               reset_n,
    input  wire signed [15:0] sample_i,
    input  wire signed [15:0] sample_q,
    input  wire               sample_valid,
    output wire               sample_ready,
    output reg                bclk,
    output reg                ws,
    output reg                data,
    output reg                frame_done,
    output reg                underrun
);
    localparam integer ACC_WIDTH = $clog2(CLOCKS_PER_FRAME +
                                           EDGES_PER_FRAME);
    localparam [ACC_WIDTH:0] FRAME_COUNT =
        (ACC_WIDTH+1)'(CLOCKS_PER_FRAME);
    localparam [ACC_WIDTH:0] EDGE_COUNT =
        (ACC_WIDTH+1)'(EDGES_PER_FRAME);
    reg [ACC_WIDTH-1:0] edge_accumulator;
    reg [31:0] shift_word;
    reg [5:0] bit_index;
    reg running;

    wire [ACC_WIDTH:0] edge_sum = {1'b0, edge_accumulator} + EDGE_COUNT;
    wire [ACC_WIDTH-1:0] edge_remainder =
        edge_sum[ACC_WIDTH-1:0] - FRAME_COUNT[ACC_WIDTH-1:0];
    wire edge_due = edge_sum >= FRAME_COUNT;
    wire final_falling_edge = running && edge_due && bclk &&
                              bit_index == 6'd31;
    assign sample_ready = !running || final_falling_edge;

    always @(posedge clk or negedge reset_n) begin
        if (!reset_n) begin
            edge_accumulator <= 0;
            shift_word <= 0;
            bit_index <= 0;
            running <= 0;
            bclk <= 0;
            ws <= 0;
            data <= 0;
            frame_done <= 0;
            underrun <= 0;
        end else begin
            frame_done <= 0;

            if (!running) begin
                bclk <= 0;
                edge_accumulator <= 0;
                if (sample_valid) begin
                    shift_word <= {sample_i, sample_q};
                    bit_index <= 0;
                    ws <= 0;
                    data <= sample_i[15];
                    running <= 1;
                end
            end else if (edge_due) begin
                edge_accumulator <= edge_remainder;
                if (!bclk) begin
                    bclk <= 1;
                end else begin
                    bclk <= 0;
                    if (bit_index == 6'd31) begin
                        frame_done <= 1;
                        bit_index <= 0;
                        ws <= 0;
                        if (sample_valid) begin
                            shift_word <= {sample_i, sample_q};
                            data <= sample_i[15];
                        end else begin
                            shift_word <= 0;
                            data <= 0;
                            underrun <= 1;
                        end
                    end else begin
                        bit_index <= bit_index + 1'b1;
                        ws <= (bit_index + 1'b1) >= 6'd16;
                        data <= shift_word[30-bit_index];
                    end
                end
            end else begin
                edge_accumulator <= edge_sum[ACC_WIDTH-1:0];
            end
        end
    end
endmodule
