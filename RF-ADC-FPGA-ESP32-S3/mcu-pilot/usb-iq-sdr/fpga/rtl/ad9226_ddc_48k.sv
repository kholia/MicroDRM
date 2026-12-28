/* Full-resolution NCO/mixer/CIC DDC for the USB-IQ receiver image. */
module ad9226_ddc_48k #(
    parameter integer ADC_WIDTH = 12,
    parameter integer CIC_DECIMATION = 625,
    parameter integer CIC_STAGES = 5,
    parameter integer CIC_WIDTH = 74,
    parameter integer CIC_OUTPUT_SHIFT = 55
) (
    input  wire               clk,
    input  wire               reset_n,
    input  wire [ADC_WIDTH-1:0] adc_data,
    input  wire               adc_otr,
    input  wire        [31:0] phase_increment,
    output reg  signed [15:0] iq_i,
    output reg  signed [15:0] iq_q,
    output reg                iq_valid,
    input  wire               iq_ready,
    output reg         [31:0] otr_count,
    output reg                otr_sticky,
    output reg                output_overrun
);
    localparam integer COUNT_WIDTH = $clog2(CIC_DECIMATION);
    localparam integer STAGE_WIDTH = $clog2(CIC_STAGES);
    localparam [COUNT_WIDTH-1:0] CIC_LAST =
        COUNT_WIDTH'(CIC_DECIMATION-1);
    localparam [STAGE_WIDTH-1:0] COMB_LAST =
        STAGE_WIDTH'(CIC_STAGES-1);
    reg [31:0] phase_accumulator;
    wire [31:0] phase_next;
    wire [31:0] otr_next;
    agm_chunked_add32 phase_add(.a(phase_accumulator),
        .b(phase_increment), .cin(1'b0), .sum(phase_next));
    agm_chunked_add32 otr_add(.a(otr_count), .b(32'b0),
        .cin(1'b1), .sum(otr_next));

    reg signed [ADC_WIDTH-1:0] adc_sample;
    reg adc_otr_registered;
    wire signed [17:0] nco_cos;
    wire signed [17:0] nco_sin;
    wire signed [17:0] adc_extended =
        {{(18-ADC_WIDTH){adc_sample[ADC_WIDTH-1]}}, adc_sample};
    wire signed [17:0] negative_sine;
    wire signed [35:0] mixer_i;
    wire signed [35:0] mixer_q;
    reg signed [35:0] mixer_i_registered;
    reg signed [35:0] mixer_q_registered;
    agm_dds_q15 nco(.clk(clk), .phase(phase_accumulator),
                    .cosine(nco_cos), .sine(nco_sin));
    agm_chunked_add18 negate_sine(.a(~nco_sin), .b(18'b0),
                                  .cin(1'b1), .sum(negative_sine));
    agm_ddc_mult18_signed mixer_mult_i(clk, adc_extended, nco_cos, mixer_i);
    agm_ddc_mult18_signed mixer_mult_q(clk, adc_extended, negative_sine,
                                      mixer_q);

    reg signed [CIC_WIDTH-1:0] integrator_i [0:CIC_STAGES-1];
    reg signed [CIC_WIDTH-1:0] integrator_q [0:CIC_STAGES-1];
    wire signed [CIC_WIDTH-1:0] integrator_next_i [0:CIC_STAGES-1];
    wire signed [CIC_WIDTH-1:0] integrator_next_q [0:CIC_STAGES-1];
    reg signed [CIC_WIDTH-1:0] comb_delay_i [0:CIC_STAGES-1];
    reg signed [CIC_WIDTH-1:0] comb_delay_q [0:CIC_STAGES-1];
    reg signed [CIC_WIDTH-1:0] comb_work_i;
    reg signed [CIC_WIDTH-1:0] comb_work_q;
    reg [STAGE_WIDTH-1:0] comb_stage;
    reg comb_busy;
    reg comb_output_pending;
    reg [COUNT_WIDTH-1:0] cic_count;

    wire signed [CIC_WIDTH-1:0] mixer_extended_i =
        {{(CIC_WIDTH-36){mixer_i_registered[35]}}, mixer_i_registered};
    wire signed [CIC_WIDTH-1:0] mixer_extended_q =
        {{(CIC_WIDTH-36){mixer_q_registered[35]}}, mixer_q_registered};
    agm_chunked_add #(.WIDTH(CIC_WIDTH), .CHUNK(9)) integrator_i0_add(
        .a(integrator_i[0]), .b(mixer_extended_i), .cin(1'b0),
        .sum(integrator_next_i[0]));
    agm_chunked_add #(.WIDTH(CIC_WIDTH), .CHUNK(9)) integrator_q0_add(
        .a(integrator_q[0]), .b(mixer_extended_q), .cin(1'b0),
        .sum(integrator_next_q[0]));
    genvar stage;
    generate
        for (stage = 1; stage < CIC_STAGES; stage = stage + 1) begin : cic
            agm_chunked_add #(.WIDTH(CIC_WIDTH), .CHUNK(9)) i_add(
                .a(integrator_i[stage]), .b(integrator_i[stage-1]),
                .cin(1'b0), .sum(integrator_next_i[stage]));
            agm_chunked_add #(.WIDTH(CIC_WIDTH), .CHUNK(9)) q_add(
                .a(integrator_q[stage]), .b(integrator_q[stage-1]),
                .cin(1'b0), .sum(integrator_next_q[stage]));
        end
    endgenerate

    reg signed [CIC_WIDTH-1:0] comb_source_i;
    reg signed [CIC_WIDTH-1:0] comb_source_q;
    reg signed [CIC_WIDTH-1:0] comb_selected_delay_i;
    reg signed [CIC_WIDTH-1:0] comb_selected_delay_q;
    wire signed [CIC_WIDTH-1:0] comb_difference_i;
    wire signed [CIC_WIDTH-1:0] comb_difference_q;
    always @* begin
        if (comb_busy) begin
            comb_source_i = comb_work_i;
            comb_source_q = comb_work_q;
            comb_selected_delay_i = comb_delay_i[comb_stage];
            comb_selected_delay_q = comb_delay_q[comb_stage];
        end else begin
            comb_source_i = integrator_i[CIC_STAGES-1];
            comb_source_q = integrator_q[CIC_STAGES-1];
            comb_selected_delay_i = comb_delay_i[0];
            comb_selected_delay_q = comb_delay_q[0];
        end
    end
    agm_chunked_add #(.WIDTH(CIC_WIDTH), .CHUNK(9)) comb_i_sub(
        .a(comb_source_i), .b(~comb_selected_delay_i), .cin(1'b1),
        .sum(comb_difference_i));
    agm_chunked_add #(.WIDTH(CIC_WIDTH), .CHUNK(9)) comb_q_sub(
        .a(comb_source_q), .b(~comb_selected_delay_q), .cin(1'b1),
        .sum(comb_difference_q));

    function automatic signed [15:0] round_saturate;
        input signed [CIC_WIDTH-1:0] value;
        reg signed [CIC_WIDTH-CIC_OUTPUT_SHIFT-1:0] integer_floor;
        reg round_up;
        begin
            integer_floor = value[CIC_WIDTH-1:CIC_OUTPUT_SHIFT];
            if (value[CIC_WIDTH-1])
                round_up = value[CIC_OUTPUT_SHIFT-1] &&
                           (|value[CIC_OUTPUT_SHIFT-2:0]);
            else
                round_up = value[CIC_OUTPUT_SHIFT-1];
            if (!value[CIC_WIDTH-1] &&
                ((|integer_floor[CIC_WIDTH-CIC_OUTPUT_SHIFT-1:15]) ||
                 ((&integer_floor[14:0]) && round_up)))
                round_saturate = 16'sh7fff;
            else if (value[CIC_WIDTH-1] &&
                     !(&integer_floor[CIC_WIDTH-CIC_OUTPUT_SHIFT-1:15]))
                round_saturate = 16'sh8000;
            else
                round_saturate = integer_floor[15:0] + round_up;
        end
    endfunction

    integer n;
    always @(posedge clk or negedge reset_n) begin
        if (!reset_n) begin
            phase_accumulator <= 0;
            adc_sample <= 0;
            adc_otr_registered <= 0;
            mixer_i_registered <= 0;
            mixer_q_registered <= 0;
            for (n = 0; n < CIC_STAGES; n = n + 1) begin
                integrator_i[n] <= 0;
                integrator_q[n] <= 0;
                comb_delay_i[n] <= 0;
                comb_delay_q[n] <= 0;
            end
            comb_work_i <= 0;
            comb_work_q <= 0;
            comb_stage <= 0;
            comb_busy <= 0;
            comb_output_pending <= 0;
            cic_count <= 0;
            iq_i <= 0;
            iq_q <= 0;
            iq_valid <= 0;
            otr_count <= 0;
            otr_sticky <= 0;
            output_overrun <= 0;
        end else begin
            phase_accumulator <= phase_next;
            /* AD9226 outputs offset binary. Invert only its real MSB to form
               signed two's complement; preserving D1/D0 is essential because
               CIC averaging can recover weak signals below one raw code. */
            adc_sample <= $signed({~adc_data[ADC_WIDTH-1],
                                   adc_data[ADC_WIDTH-2:0]});
            adc_otr_registered <= adc_otr;
            mixer_i_registered <= mixer_i;
            mixer_q_registered <= mixer_q;
            for (n = 0; n < CIC_STAGES; n = n + 1) begin
                integrator_i[n] <= integrator_next_i[n];
                integrator_q[n] <= integrator_next_q[n];
            end

            if (adc_otr_registered) begin
                otr_sticky <= 1;
                if (otr_count != 32'hffffffff) otr_count <= otr_next;
            end
            if (iq_valid && iq_ready) iq_valid <= 0;

            if (cic_count == CIC_LAST) begin
                cic_count <= 0;
                if (!comb_busy) begin
                    comb_work_i <= comb_difference_i;
                    comb_work_q <= comb_difference_q;
                    comb_delay_i[0] <= integrator_i[CIC_STAGES-1];
                    comb_delay_q[0] <= integrator_q[CIC_STAGES-1];
                    comb_stage <= 1;
                    comb_busy <= 1;
                end else begin
                    output_overrun <= 1;
                end
            end else begin
                cic_count <= cic_count + 1'b1;
            end

            if (comb_busy) begin
                comb_work_i <= comb_difference_i;
                comb_work_q <= comb_difference_q;
                comb_delay_i[comb_stage] <= comb_work_i;
                comb_delay_q[comb_stage] <= comb_work_q;
                if (comb_stage == COMB_LAST) begin
                    comb_busy <= 0;
                    comb_output_pending <= 1;
                end else begin
                    comb_stage <= comb_stage + 1'b1;
                end
            end

            if (comb_output_pending) begin
                comb_output_pending <= 0;
                if (!iq_valid || iq_ready) begin
                    iq_i <= round_saturate(comb_work_i);
                    iq_q <= round_saturate(comb_work_q);
                    iq_valid <= 1;
                end else begin
                    output_overrun <= 1;
                end
            end
        end
    end
endmodule
