/* Complete verified channel/equalizer data plane plus physical S3 link. */
module drm_equalized_link (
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
    output logic               spi_clk,
    output logic               spi_data,
    output logic               spi_cs_n,
    output logic               frame_done,
    output logic               format_error
);
    logic p_cfg_ready, tx_frame_ready;
    logic signed [15:0] p_i, p_q;
    logic [15:0] p_channel;
    logic [8:0] p_carrier;
    logic [31:0] p_sequence;
    logic [1:0] p_mode;
    logic [2:0] p_occupancy;
    logic signed [7:0] p_symbol;
    logic p_valid, p_ready, p_done, p_error, tx_error, tx_cell_ready;
    logic [31:0] accepted_sequence;
    logic [8:0] accepted_carrier_count;
    logic [1:0] accepted_mode;
    logic [2:0] accepted_occupancy;
    logic signed [7:0] accepted_symbol;
    logic [9:0] emitted_cells;
    logic metadata_error;

    assign cfg_ready = p_cfg_ready && tx_frame_ready;
    assign p_ready = tx_cell_ready;

    /* Independently check the metadata/order crossing the pipeline/transport
       boundary. A future scheduler bug must become a sticky format failure,
       not a syntactically valid packet labelled as the wrong symbol. */
    always_ff @(posedge clk or negedge reset_n) begin
        if (!reset_n) begin
            accepted_sequence <= 0;
            accepted_carrier_count <= 0;
            accepted_mode <= 0;
            accepted_occupancy <= 0;
            accepted_symbol <= 0;
            emitted_cells <= 0;
            metadata_error <= 0;
        end else begin
            if (cfg_valid && cfg_ready) begin
                accepted_sequence <= cfg_sequence;
                accepted_carrier_count <= cfg_carrier_count;
                accepted_mode <= cfg_robustness_mode;
                accepted_occupancy <= cfg_spectrum_occupancy;
                accepted_symbol <= cfg_symbol_id;
                emitted_cells <= 0;
                metadata_error <= 0;
            end
            if (p_valid && p_ready) begin
                if (p_carrier != emitted_cells[8:0] ||
                    p_sequence != accepted_sequence ||
                    p_mode != accepted_mode ||
                    p_occupancy != accepted_occupancy ||
                    p_symbol != accepted_symbol)
                    metadata_error <= 1;
                emitted_cells <= emitted_cells + 1'b1;
            end
            if (p_done && emitted_cells != {1'b0, accepted_carrier_count})
                metadata_error <= 1;
        end
    end

    drm_equalized_pipeline pipeline (
        .clk(clk), .reset_n(reset_n),
        .cfg_valid(cfg_valid && cfg_ready), .cfg_ready(p_cfg_ready),
        .cfg_sequence(cfg_sequence), .cfg_carrier_count(cfg_carrier_count),
        .cfg_pilot_count(cfg_pilot_count), .cfg_tap_count(cfg_tap_count),
        .cfg_robustness_mode(cfg_robustness_mode),
        .cfg_spectrum_occupancy(cfg_spectrum_occupancy),
        .cfg_symbol_id(cfg_symbol_id),
        .coeff_i(coeff_i), .coeff_q(coeff_q),
        .coeff_valid(coeff_valid), .coeff_ready(coeff_ready),
        .coeff_last(coeff_last),
        .pilot_i_q7(pilot_i_q7), .pilot_q_q7(pilot_q_q7),
        .pilot_valid(pilot_valid), .pilot_ready(pilot_ready),
        .pilot_last(pilot_last),
        .received_i(received_i), .received_q(received_q),
        .received_valid(received_valid), .received_ready(received_ready),
        .received_last(received_last),
        .start(start), .start_ready(start_ready),
        .signal_i_q8(p_i), .signal_q_q8(p_q),
        .channel_mag_q8(p_channel), .out_carrier(p_carrier),
        .out_sequence(p_sequence), .out_robustness_mode(p_mode),
        .out_spectrum_occupancy(p_occupancy), .out_symbol_id(p_symbol),
        .out_valid(p_valid), .out_ready(p_ready), .frame_done(p_done),
        .format_error(p_error));

    drm_equalized_spi_tx #(.DIVIDER(4)) transport (
        .clk(clk), .reset_n(reset_n),
        .frame_valid(cfg_valid && cfg_ready), .frame_ready(tx_frame_ready),
        .frame_sequence(cfg_sequence), .frame_cell_count(cfg_carrier_count),
        .frame_robustness_mode(cfg_robustness_mode),
        .frame_spectrum_occupancy(cfg_spectrum_occupancy),
        .frame_symbol_id(cfg_symbol_id),
        .cell_i_q8(p_i), .cell_q_q8(p_q), .cell_channel_q8(p_channel),
        .cell_valid(p_valid), .cell_ready(tx_cell_ready),
        .spi_clk(spi_clk), .spi_data(spi_data), .spi_cs_n(spi_cs_n),
        .frame_done(frame_done), .format_error(tx_error));

    assign format_error = p_error || tx_error || metadata_error;
endmodule
