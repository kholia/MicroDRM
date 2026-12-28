// Area and digital-function probe. The board clocking must place the ADC
// data eye at clk. This module starts with the parallel capture registers.
module ms9280_2k_probe (
    input wire clk,
    input wire rst,
    input wire [9:0] adc_data,
    input wire adc_otr,
    output wire [15:0] i_out,
    output wire [15:0] q_out,
    output wire out_valid,
    output reg out_otr
);

    parameter DECIMATION = 640;
    localparam MIX_WIDTH = 11;
    localparam CIC_WIDTH = MIX_WIDTH + $clog2(DECIMATION*DECIMATION*DECIMATION);

    reg [9:0] adc_sample;
    reg adc_overrange;
    reg signed [MIX_WIDTH-1:0] mixer_i, mixer_q;
    reg mixer_overrange;
    reg [1:0] phase;
    wire signed [MIX_WIDTH-1:0] centered = {
        ~adc_sample[9], ~adc_sample[9], adc_sample[8:0]
    };

    always @(posedge clk) begin
        if (rst) begin
            adc_sample <= 10'h200;
            adc_overrange <= 1'b0;
            phase <= 2'b0;
            mixer_i <= 0;
            mixer_q <= 0;
            mixer_overrange <= 1'b0;
        end else begin
            adc_sample <= adc_data;
            adc_overrange <= adc_otr;
            phase <= phase + 1'b1;
            mixer_i <= phase[0] ? 0 : (phase[1] ? -centered : centered);
            mixer_q <= phase[0] ? (phase[1] ? centered : -centered) : 0;
            mixer_overrange <= adc_overrange;
        end
    end

    reg [$clog2(DECIMATION)-1:0] count;
    wire decimate = count == DECIMATION-1;
    reg [1:0] comb_valid;
    reg block_overrange;
    reg [1:0] overrange_ready;

    always @(posedge clk) begin
        if (rst) begin
            count <= 0;
            comb_valid <= 0;
            out_otr <= 0;
            block_overrange <= 0;
            overrange_ready <= 0;
        end else begin
            count <= decimate ? 0 : count + 1'b1;
            comb_valid <= {comb_valid[0], decimate};
            if (decimate) begin
                overrange_ready[0] <= block_overrange | mixer_overrange;
                block_overrange <= 0;
            end else begin
                block_overrange <= block_overrange | mixer_overrange;
            end
            if (comb_valid[0])
                overrange_ready[1] <= overrange_ready[0];
            if (comb_valid[1])
                out_otr <= overrange_ready[1];
        end
    end

    wire [CIC_WIDTH-1:0] i_full, q_full;
    ms9280_2k_cic_lane #(.WIDTH(CIC_WIDTH)) i_lane (
        .clk(clk), .rst(rst), .sample(mixer_i), .decimate(decimate),
        .comb_valid(comb_valid), .output_sample(i_full), .out_valid(out_valid)
    );
    ms9280_2k_cic_lane #(.WIDTH(CIC_WIDTH)) q_lane (
        .clk(clk), .rst(rst), .sample(mixer_q), .decimate(decimate),
        .comb_valid(comb_valid), .output_sample(q_full), .out_valid()
    );
    assign i_out = i_full[CIC_WIDTH-1 -: 16];
    assign q_out = q_full[CIC_WIDTH-1 -: 16];
endmodule

module ms9280_2k_cic_lane #(parameter WIDTH = 39) (
    input wire clk,
    input wire rst,
    input wire signed [10:0] sample,
    input wire decimate,
    input wire [1:0] comb_valid,
    output reg [WIDTH-1:0] output_sample,
    output reg out_valid
);
    reg [WIDTH-1:0] integrator1, integrator2, integrator3;
    reg [WIDTH-1:0] history1, history2, history3;
    reg [WIDTH-1:0] comb1, comb2;
    wire signed [WIDTH-1:0] extended_sample = sample;

    always @(posedge clk) begin
        if (rst) begin
            integrator1 <= 0;
            integrator2 <= 0;
            integrator3 <= 0;
            history1 <= 0;
            history2 <= 0;
            history3 <= 0;
            comb1 <= 0;
            comb2 <= 0;
            output_sample <= 0;
            out_valid <= 0;
        end else begin
            integrator1 <= integrator1 + extended_sample;
            integrator2 <= integrator2 + integrator1;
            integrator3 <= integrator3 + integrator2;
            if (decimate) begin
                comb1 <= integrator3 - history1;
                history1 <= integrator3;
            end
            if (comb_valid[0]) begin
                comb2 <= comb1 - history2;
                history2 <= comb1;
            end
            if (comb_valid[1]) begin
                output_sample <= comb2 - history3;
                history3 <= comb2;
            end
            out_valid <= comb_valid[1];
        end
    end
endmodule
