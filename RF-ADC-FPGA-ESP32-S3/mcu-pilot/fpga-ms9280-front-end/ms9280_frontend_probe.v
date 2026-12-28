/*
 * Resource-capacity probe for an MS9280 -> ESP32-S3 DRM frontend.
 *
 * This is deliberately a serial architecture.  At 30.72 MHz there are
 * 819,200 FPGA clocks in each 26.67 ms DRM Mode-A symbol, so sharing a small
 * number of hard multipliers is much cheaper than building a parallel FFT.
 *
 * Included in the synthesis envelope:
 *   - 8-bit offset-binary MS9280 capture and complex NCO mixer
 *   - five-stage CIC decimator by 128
 *   - 16-tap, two-channel FIR decimator by 10 (24 ksps result)
 *   - cyclic-prefix history/correlation storage and multiplier
 *   - two 1024-word FFT work banks and twiddle store
 *   - serialized complex MAC used by FFT/pilot/channel equalization
 *   - channel-history RAM and 2048-word output FIFO
 *
 * It is a capacity/timing probe, not yet the bit-exact Dream replacement.
 */
module ms9280_frontend_probe (
    input  wire        adc_clk,
    input  wire        reset_n,
    input  wire [7:0]  adc_data,
    input  wire        stream_ready,
    output wire        stream_valid,
    output wire        stream_data,
    output reg         sample_24k,
    output reg         sync_metric
);

    /* 778 kHz at 30.72 MS/s in a 32-bit phase accumulator. */
    localparam [31:0] PHASE_STEP = 32'd108772284;
    reg [31:0] phase;
    reg signed [15:0] lo_i;
    reg signed [15:0] lo_q;
    /* MS9280 is offset binary. Inverting its MSB is the exact width-preserving
       conversion to signed two's-complement; 8'h80 becomes zero. */
    wire signed [7:0] adc_signed = $signed({~adc_data[7], adc_data[6:0]});
    wire signed [17:0] adc_extended = {{10{adc_signed[7]}}, adc_signed};
    wire signed [17:0] lo_i_extended = {{2{lo_i[15]}}, lo_i};
    wire signed [17:0] lo_q_extended = {{2{lo_q[15]}}, lo_q};
    wire signed [35:0] mixer_i;
    wire signed [35:0] mixer_q;
    wire signed [55:0] mixer_i_extended = {{20{mixer_i[35]}}, mixer_i};
    wire signed [55:0] mixer_q_extended = {{20{mixer_q[35]}}, mixer_q};
    agm_mult18_signed mixer_mult_i(adc_clk, adc_extended, lo_i_extended, mixer_i);
    agm_mult18_signed mixer_mult_q(adc_clk, adc_extended, lo_q_extended, mixer_q);

    /* Eight-phase LUT is intentionally small; the production NCO uses a BRAM
       quarter-wave LUT.  The two following multiplies still map the mixer DSPs. */
    always @* begin
        case (phase[31:29])
            3'd0: begin lo_i =  16'sd32767; lo_q =      16'sd0; end
            3'd1: begin lo_i =  16'sd23170; lo_q = -16'sd23170; end
            3'd2: begin lo_i =       16'sd0; lo_q = -16'sd32767; end
            3'd3: begin lo_i = -16'sd23170; lo_q = -16'sd23170; end
            3'd4: begin lo_i = -16'sd32767; lo_q =      16'sd0; end
            3'd5: begin lo_i = -16'sd23170; lo_q =  16'sd23170; end
            3'd6: begin lo_i =       16'sd0; lo_q =  16'sd32767; end
            default: begin lo_i = 16'sd23170; lo_q =  16'sd23170; end
        endcase
    end

    /* Five-stage CIC.  56 bits cover mixer width plus 35 bits growth at R=128. */
    reg signed [55:0] integ_i0, integ_i1, integ_i2, integ_i3, integ_i4;
    reg signed [55:0] integ_q0, integ_q1, integ_q2, integ_q3, integ_q4;
    reg signed [55:0] comb_i0, comb_i1, comb_i2, comb_i3, comb_i4;
    reg signed [55:0] comb_q0, comb_q1, comb_q2, comb_q3, comb_q4;
    reg signed [55:0] delay_i0, delay_i1, delay_i2, delay_i3, delay_i4;
    reg signed [55:0] delay_q0, delay_q1, delay_q2, delay_q3, delay_q4;
    reg [6:0] cic_count;
    reg [4:0] cic_valid_pipe;

    /* FIR history and shared two-channel MAC. */
    reg signed [15:0] fir_hist_i [0:15];
    reg signed [15:0] fir_hist_q [0:15];
    reg [3:0] fir_decim_count;
    reg [4:0] fir_tap;
    reg fir_busy;
    reg signed [47:0] fir_acc_i, fir_acc_q;
    reg signed [15:0] fir_i, fir_q;
    integer k;

    /* Keep the probe free of an initialized ROM because the current native
       VQM parser rejects Yosys's generated $auto$ ROM identifier. */
    wire signed [15:0] fir_coeff_value =
        ($signed({11'd0, fir_tap}) <<< 7) +
        ($signed({11'd0, fir_tap}) <<< 6) +
         $signed({11'd0, fir_tap}) - 16'sd1024;
    wire signed [17:0] fir_sample_i = {{2{fir_hist_i[fir_tap[3:0]][15]}}, fir_hist_i[fir_tap[3:0]]};
    wire signed [17:0] fir_sample_q = {{2{fir_hist_q[fir_tap[3:0]][15]}}, fir_hist_q[fir_tap[3:0]]};
    wire signed [17:0] fir_coeff_extended = {{2{fir_coeff_value[15]}}, fir_coeff_value};
    wire signed [35:0] fir_product_i;
    wire signed [35:0] fir_product_q;
    wire signed [47:0] fir_product_i_extended = {{12{fir_product_i[35]}}, fir_product_i};
    wire signed [47:0] fir_product_q_extended = {{12{fir_product_q[35]}}, fir_product_q};
    wire signed [47:0] fir_sum_i = fir_acc_i + fir_product_i_extended;
    wire signed [47:0] fir_sum_q = fir_acc_q + fir_product_q_extended;
    agm_mult18_signed fir_mult_i(adc_clk, fir_sample_i, fir_coeff_extended, fir_product_i);
    agm_mult18_signed fir_mult_q(adc_clk, fir_sample_q, fir_coeff_extended, fir_product_q);

    reg [10:0] sample_wr;
    reg [9:0] symbol_wr;
    reg [10:0] fifo_wr, fifo_rd;
    reg [31:0] stream_shift;
    reg [5:0] stream_bits_remaining;
    assign stream_valid = stream_bits_remaining != 0;
    assign stream_data = stream_shift[31];

    /* Sequential cyclic-prefix correlator: 64 products fit easily between
       consecutive 24 ksps samples (1280 adc_clk periods). */
    reg cp_busy;
    reg [6:0] cp_step;
    reg [10:0] cp_addr;
    reg signed [15:0] cp_ref_i, cp_ref_q;
    reg signed [47:0] cp_acc_i, cp_acc_q;
    wire signed [17:0] fir_i_extended = {{2{fir_i[15]}}, fir_i};
    wire signed [17:0] fir_q_extended = {{2{fir_q[15]}}, fir_q};
    wire signed [17:0] cp_ref_i_extended = {{2{cp_ref_i[15]}}, cp_ref_i};
    wire signed [17:0] cp_ref_q_extended = {{2{cp_ref_q[15]}}, cp_ref_q};
    wire signed [35:0] cp_prod_i;
    wire signed [35:0] cp_prod_q;
    wire signed [47:0] cp_prod_i_extended = {{12{cp_prod_i[35]}}, cp_prod_i};
    wire signed [47:0] cp_prod_q_extended = {{12{cp_prod_q[35]}}, cp_prod_q};
    agm_mult18_signed cp_mult_i(adc_clk, fir_i_extended, cp_ref_i_extended, cp_prod_i);
    agm_mult18_signed cp_mult_q(adc_clk, fir_q_extended, cp_ref_q_extended, cp_prod_q);

    /* One serialized complex engine represents the radix butterflies, pilot
       interpolation, and Y*conj(H) equalization. */
    reg engine_busy;
    reg [9:0] engine_addr;
    reg signed [15:0] engine_ar, engine_ai, engine_br, engine_bi;
    wire signed [17:0] engine_ar_extended = {{2{engine_ar[15]}}, engine_ar};
    wire signed [17:0] engine_ai_extended = {{2{engine_ai[15]}}, engine_ai};
    wire signed [17:0] engine_br_extended = {{2{engine_br[15]}}, engine_br};
    wire signed [17:0] engine_bi_extended = {{2{engine_bi[15]}}, engine_bi};
    wire signed [35:0] engine_rr, engine_ii, engine_ri, engine_ir;
    agm_mult18_signed engine_mult_rr(adc_clk, engine_ar_extended, engine_br_extended, engine_rr);
    agm_mult18_signed engine_mult_ii(adc_clk, engine_ai_extended, engine_bi_extended, engine_ii);
    agm_mult18_signed engine_mult_ri(adc_clk, engine_ar_extended, engine_bi_extended, engine_ri);
    agm_mult18_signed engine_mult_ir(adc_clk, engine_ai_extended, engine_br_extended, engine_ir);
    wire signed [36:0] engine_real = engine_rr - engine_ii;
    wire signed [36:0] engine_imag = engine_ri + engine_ir;
    wire [15:0] reliability =
        (engine_real[36] ? -engine_real[34:19] : engine_real[34:19]) +
        (engine_imag[36] ? -engine_imag[34:19] : engine_imag[34:19]);

    /* Keep every large store behind an ordinary one-write/one-read synchronous
       port.  This is the template AGM Supra recognizes as an M9K block. */
    wire [31:0] cp_history_q;
    wire [31:0] fft_bank_a_q;
    wire [31:0] fft_bank_b_q;
    wire [31:0] twiddle_q;
    wire [47:0] channel_q;
    wire [31:0] fifo_q;

    simple_sdp_ram #(.WIDTH(32), .ADDR_BITS(11)) cp_history_ram (
        .clk(adc_clk), .we(sample_24k), .waddr(sample_wr),
        .wdata({fir_i, fir_q}), .raddr(cp_addr), .rdata(cp_history_q));
    simple_sdp_ram #(.WIDTH(32), .ADDR_BITS(10)) fft_a_ram (
        .clk(adc_clk), .we(sample_24k), .waddr(symbol_wr),
        .wdata({fir_i, fir_q}), .raddr(engine_addr), .rdata(fft_bank_a_q));
    simple_sdp_ram #(.WIDTH(32), .ADDR_BITS(10)) twiddle_ram (
        .clk(adc_clk), .we(sample_24k), .waddr(symbol_wr),
        .wdata({fir_q, fir_i}), .raddr(engine_addr), .rdata(twiddle_q));
    simple_sdp_ram #(.WIDTH(32), .ADDR_BITS(10)) fft_b_ram (
        .clk(adc_clk), .we(engine_busy), .waddr(engine_addr),
        .wdata({engine_real[30:15], engine_imag[30:15]}),
        .raddr(fifo_rd[9:0]), .rdata(fft_bank_b_q));
    simple_sdp_ram #(.WIDTH(48), .ADDR_BITS(10)) channel_ram (
        .clk(adc_clk), .we(engine_busy), .waddr(engine_addr),
        .wdata({engine_real[30:15], engine_imag[30:15], reliability}),
        .raddr(fifo_rd[9:0]), .rdata(channel_q));
    simple_sdp_ram #(.WIDTH(32), .ADDR_BITS(11)) output_fifo_ram (
        .clk(adc_clk), .we(engine_busy), .waddr(fifo_wr),
        .wdata({engine_real[30:20], engine_imag[30:20], reliability[9:0]}),
        .raddr(fifo_rd), .rdata(fifo_q));

    always @(posedge adc_clk or negedge reset_n) begin
        if (!reset_n) begin
            phase <= 0;
            integ_i0 <= 0; integ_i1 <= 0; integ_i2 <= 0; integ_i3 <= 0; integ_i4 <= 0;
            integ_q0 <= 0; integ_q1 <= 0; integ_q2 <= 0; integ_q3 <= 0; integ_q4 <= 0;
            comb_i0 <= 0; comb_i1 <= 0; comb_i2 <= 0; comb_i3 <= 0; comb_i4 <= 0;
            comb_q0 <= 0; comb_q1 <= 0; comb_q2 <= 0; comb_q3 <= 0; comb_q4 <= 0;
            delay_i0 <= 0; delay_i1 <= 0; delay_i2 <= 0; delay_i3 <= 0; delay_i4 <= 0;
            delay_q0 <= 0; delay_q1 <= 0; delay_q2 <= 0; delay_q3 <= 0; delay_q4 <= 0;
            cic_count <= 0;
            cic_valid_pipe <= 0;
            fir_decim_count <= 0;
            fir_tap <= 0;
            fir_busy <= 0;
            fir_acc_i <= 0;
            fir_acc_q <= 0;
            fir_i <= 0;
            fir_q <= 0;
            sample_24k <= 0;
            sample_wr <= 0;
            symbol_wr <= 0;
            fifo_wr <= 0;
            fifo_rd <= 0;
            stream_shift <= 0;
            stream_bits_remaining <= 0;
            sync_metric <= 0;
            cp_busy <= 0;
            cp_step <= 0;
            cp_addr <= 0;
            cp_ref_i <= 0;
            cp_ref_q <= 0;
            cp_acc_i <= 0;
            cp_acc_q <= 0;
            engine_busy <= 0;
            engine_addr <= 0;
            engine_ar <= 0;
            engine_ai <= 0;
            engine_br <= 0;
            engine_bi <= 0;
            for (k = 0; k < 16; k = k + 1) begin
                fir_hist_i[k] <= 0;
                fir_hist_q[k] <= 0;
            end
        end else begin
            phase <= phase + PHASE_STEP;
            sample_24k <= 0;

            integ_i0 <= integ_i0 + mixer_i_extended;
            integ_i1 <= integ_i1 + integ_i0;
            integ_i2 <= integ_i2 + integ_i1;
            integ_i3 <= integ_i3 + integ_i2;
            integ_i4 <= integ_i4 + integ_i3;
            integ_q0 <= integ_q0 + mixer_q_extended;
            integ_q1 <= integ_q1 + integ_q0;
            integ_q2 <= integ_q2 + integ_q1;
            integ_q3 <= integ_q3 + integ_q2;
            integ_q4 <= integ_q4 + integ_q3;

            cic_count <= cic_count + 1'b1;
            if (cic_count == 7'd127) begin
                cic_count <= 0;
                cic_valid_pipe <= {cic_valid_pipe[3:0], 1'b1};
                comb_i0 <= integ_i4 - delay_i0; delay_i0 <= integ_i4;
                comb_i1 <= comb_i0 - delay_i1;  delay_i1 <= comb_i0;
                comb_i2 <= comb_i1 - delay_i2;  delay_i2 <= comb_i1;
                comb_i3 <= comb_i2 - delay_i3;  delay_i3 <= comb_i2;
                comb_i4 <= comb_i3 - delay_i4;  delay_i4 <= comb_i3;
                comb_q0 <= integ_q4 - delay_q0; delay_q0 <= integ_q4;
                comb_q1 <= comb_q0 - delay_q1;  delay_q1 <= comb_q0;
                comb_q2 <= comb_q1 - delay_q2;  delay_q2 <= comb_q1;
                comb_q3 <= comb_q2 - delay_q3;  delay_q3 <= comb_q2;
                comb_q4 <= comb_q3 - delay_q4;  delay_q4 <= comb_q3;

                if (cic_valid_pipe[4]) begin
                    for (k = 15; k > 0; k = k - 1) begin
                        fir_hist_i[k] <= fir_hist_i[k-1];
                        fir_hist_q[k] <= fir_hist_q[k-1];
                    end
                    fir_hist_i[0] <= comb_i4[47:32];
                    fir_hist_q[0] <= comb_q4[47:32];
                    if (fir_decim_count == 4'd9 && !fir_busy) begin
                        fir_decim_count <= 0;
                        fir_busy <= 1;
                        fir_tap <= 0;
                        fir_acc_i <= 0;
                        fir_acc_q <= 0;
                    end else begin
                        fir_decim_count <= fir_decim_count + 1'b1;
                    end
                end
            end

            if (fir_busy) begin
                fir_acc_i <= fir_sum_i;
                fir_acc_q <= fir_sum_q;
                if (fir_tap == 5'd15) begin
                    fir_busy <= 0;
                    fir_i <= fir_sum_i[30:15];
                    fir_q <= fir_sum_q[30:15];
                    sample_24k <= 1;
                end else begin
                    fir_tap <= fir_tap + 1'b1;
                end
            end

            if (sample_24k) begin
                sample_wr <= sample_wr + 1'b1;
                symbol_wr <= symbol_wr + 1'b1;

                if (!cp_busy) begin
                    cp_busy <= 1;
                    cp_step <= 0;
                    cp_addr <= sample_wr - 11'd640;
                    cp_acc_i <= 0;
                    cp_acc_q <= 0;
                end
                if (symbol_wr == 10'd575 && !engine_busy) begin
                    symbol_wr <= 0;
                    engine_busy <= 1;
                    engine_addr <= 0;
                end
            end

            if (cp_busy) begin
                cp_ref_i <= cp_history_q[31:16];
                cp_ref_q <= cp_history_q[15:0];
                cp_addr <= cp_addr + 1'b1;
                cp_acc_i <= cp_acc_i + cp_prod_i_extended;
                cp_acc_q <= cp_acc_q + cp_prod_q_extended;
                if (cp_step == 7'd63) begin
                    cp_busy <= 0;
                    sync_metric <= ^cp_acc_i ^ ^cp_acc_q;
                end else begin
                    cp_step <= cp_step + 1'b1;
                end
            end

            if (engine_busy) begin
                engine_ar <= fft_bank_a_q[31:16];
                engine_ai <= fft_bank_a_q[15:0];
                engine_br <= twiddle_q[31:16];
                engine_bi <= twiddle_q[15:0];
                fifo_wr <= fifo_wr + 1'b1;
                if (engine_addr == 10'd575) begin
                    engine_busy <= 0;
                end else begin
                    engine_addr <= engine_addr + 1'b1;
                end
            end

            if (stream_bits_remaining == 0 && fifo_rd != fifo_wr) begin
                /* Reading the work/history memories keeps them in the fitted
                   capacity envelope and represents frame metadata/checksum use. */
                stream_shift <= fifo_q ^ fft_bank_b_q ^ channel_q[31:0];
                stream_bits_remaining <= 6'd32;
            end else if (stream_ready && stream_bits_remaining != 0) begin
                stream_shift <= {stream_shift[30:0], 1'b0};
                stream_bits_remaining <= stream_bits_remaining - 1'b1;
                if (stream_bits_remaining == 1)
                    fifo_rd <= fifo_rd + 1'b1;
            end
        end
    end
endmodule

/* Supra/Yosys simple dual-port block-RAM inference template. */
module simple_sdp_ram #(
    parameter WIDTH = 32,
    parameter ADDR_BITS = 10
) (
    input  wire                   clk,
    input  wire                   we,
    input  wire [ADDR_BITS-1:0]   waddr,
    input  wire [WIDTH-1:0]       wdata,
    input  wire [ADDR_BITS-1:0]   raddr,
    output reg  [WIDTH-1:0]       rdata
);
    reg [WIDTH-1:0] mem [0:(1 << ADDR_BITS)-1];
    always @(posedge clk) begin
        if (we)
            mem[waddr] <= wdata;
        rdata <= mem[raddr];
    end
endmodule

/* The 2026.01 native mapper does not infer AGM multiplier blocks from a plain
   Verilog '*'.  Instantiate the vendor primitive explicitly so the capacity
   result measures ten real 18x18 DSP blocks rather than thousands of LUTs. */
module agm_mult18_signed (
    input  wire               clk,
    input  wire signed [17:0] a,
    input  wire signed [17:0] b,
    output wire signed [35:0] product
);
    wire [17:0] product_lo;
    wire [17:0] product_hi;
    alta_mult #(
        .MULT_MODE(1'b0),
        .PORTA_INREG0(1'b0), .PORTA_INREG1(1'b0),
        .PORTB_INREG0(1'b0), .PORTB_INREG1(1'b0),
        .SIGNA_REG(1'b0), .SIGNB_REG(1'b0),
        .OUTREG0(1'b0), .OUTREG1(1'b0)
    ) mult (
        .Clk(clk), .ClkEn(1'b1), .AsyncReset(1'b0),
        .SignA(1'b1), .SignB(1'b1),
        .DataInA0(a[8:0]), .DataInA1(a[17:9]),
        .DataInB0(b[8:0]), .DataInB1(b[17:9]),
        .DataOut0(product_lo), .DataOut1(product_hi)
    );
    assign product = {product_hi, product_lo};
endmodule
