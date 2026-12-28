/* One Cyclone-IV PLL converts either supported reference to exactly 30 MHz.
 * The DDC's /625 CIC and /2 FIR then produce exactly 24 ksps. */
module cyclone4_clocking #(
    parameter integer REFERENCE_HZ = 27000000
) (
    input  wire ref_clk,
    output wire sample_clk,
    output wire locked
);
    localparam integer REF_PERIOD_PS =
        (REFERENCE_HZ == 27000000) ? 37037 : 20000;
    localparam integer PLL_MULTIPLY =
        (REFERENCE_HZ == 27000000) ? 10 : 3;
    localparam integer PLL_DIVIDE =
        (REFERENCE_HZ == 27000000) ? 9 : 5;

    initial begin
        if (REFERENCE_HZ != 27000000 && REFERENCE_HZ != 50000000)
            $error("cyclone4_clocking supports only 27 MHz or 50 MHz");
    end

    wire [4:0] pll_clk;
    wire pll_locked;

    altpll #(
        .bandwidth_type("LOW"),
        .clk0_divide_by(PLL_DIVIDE),
        .clk0_duty_cycle(50),
        .clk0_multiply_by(PLL_MULTIPLY),
        .clk0_phase_shift("0"),
        .compensate_clock("CLK0"),
        .inclk0_input_frequency(REF_PERIOD_PS),
        .intended_device_family("Cyclone IV E"),
        .operation_mode("NORMAL"),
        .pll_type("AUTO"),
        .port_clk0("PORT_USED"),
        .port_inclk0("PORT_USED"),
        .port_locked("PORT_USED"),
        .width_clock(5)
    ) reference_to_30m (
        .areset(1'b0),
        .inclk({1'b0, ref_clk}),
        .clk(pll_clk),
        .locked(pll_locked)
    );

    assign sample_clk = pll_clk[0];
    assign locked = pll_locked;
endmodule
