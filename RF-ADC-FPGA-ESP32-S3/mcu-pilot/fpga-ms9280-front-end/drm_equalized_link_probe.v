/* Fitting wrapper for the joined Wiener/history/equalizer/SPI data plane. */
`include "drm_channel_wiener_fir_q15.sv"
`include "drm_equalizer_q8.sv"
`include "drm_equalized_pipeline.sv"
`include "drm_equalized_spi_tx.sv"
`include "drm_equalized_link.sv"

module drm_equalized_link_probe (
    input  wire link_clk,
    input  wire reset_n,
    input  wire data_i_bit,
    input  wire data_q_bit,
    input  wire data_shift,
    input  wire cfg_valid,
    input  wire coefficient_valid,
    input  wire coefficient_last,
    input  wire pilot_valid,
    input  wire pilot_last,
    input  wire received_valid,
    input  wire received_last,
    input  wire start,
    output wire ready_status,
    output wire spi_clk,
    output wire spi_data,
    output wire spi_cs_n,
    output wire frame_done,
    output wire format_error
);
    reg signed [17:0] data_i, data_q;
    wire cfg_ready, coefficient_ready, pilot_ready, received_ready, start_ready;
    always @(posedge link_clk) begin
        if (data_shift) begin
            data_i <= {data_i[16:0], data_i_bit};
            data_q <= {data_q[16:0], data_q_bit};
        end
    end
    drm_equalized_link link (
        .clk(link_clk), .reset_n(reset_n),
        .cfg_valid(cfg_valid), .cfg_ready(cfg_ready),
        .cfg_sequence(32'h12345678), .cfg_carrier_count(9'd207),
        .cfg_pilot_count(8'd104), .cfg_tap_count(4'd11),
        .cfg_robustness_mode(2'd1), .cfg_spectrum_occupancy(3'd3),
        .cfg_symbol_id(-8'sd11),
        .coeff_i(data_i[15:0]), .coeff_q(data_q[15:0]),
        .coeff_valid(coefficient_valid), .coeff_ready(coefficient_ready),
        .coeff_last(coefficient_last),
        .pilot_i_q7(data_i), .pilot_q_q7(data_q),
        .pilot_valid(pilot_valid), .pilot_ready(pilot_ready),
        .pilot_last(pilot_last),
        .received_i(data_i[15:0]), .received_q(data_q[15:0]),
        .received_valid(received_valid), .received_ready(received_ready),
        .received_last(received_last),
        .start(start), .start_ready(start_ready),
        .spi_clk(spi_clk), .spi_data(spi_data), .spi_cs_n(spi_cs_n),
        .frame_done(frame_done), .format_error(format_error));
    assign ready_status = cfg_ready ^ coefficient_ready ^ pilot_ready ^
                          received_ready ^ start_ready;
endmodule
