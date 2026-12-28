/* Behavioral model for the AGM alta_mult primitive used by Verilator only.
 * The production RTL continues to instantiate the real hard multiplier. */
module alta_mult #(
    parameter MULT_MODE = 1'b0,
    parameter PORTA_INREG0 = 1'b0,
    parameter PORTA_INREG1 = 1'b0,
    parameter PORTB_INREG0 = 1'b0,
    parameter PORTB_INREG1 = 1'b0,
    parameter SIGNA_REG = 1'b0,
    parameter SIGNB_REG = 1'b0,
    parameter OUTREG0 = 1'b0,
    parameter OUTREG1 = 1'b0
) (
    input  wire        Clk,
    input  wire        ClkEn,
    input  wire        AsyncReset,
    input  wire        SignA,
    input  wire        SignB,
    input  wire [8:0]  DataInA0,
    input  wire [8:0]  DataInB0,
    input  wire [8:0]  DataInA1,
    input  wire [8:0]  DataInB1,
    output wire [17:0] DataOut0,
    output wire [17:0] DataOut1
);
    /* One leading bit represents either sign extension or unsigned zero
       extension. Low output bits match the primitive for all sign modes. */
    wire signed [18:0] a18 = SignA
        ? $signed({DataInA1[8], DataInA1, DataInA0})
        : $signed({1'b0, DataInA1, DataInA0});
    wire signed [18:0] b18 = SignB
        ? $signed({DataInB1[8], DataInB1, DataInB0})
        : $signed({1'b0, DataInB1, DataInB0});
    wire signed [9:0] a9_lo = SignA
        ? $signed({DataInA0[8], DataInA0}) : $signed({1'b0, DataInA0});
    wire signed [9:0] b9_lo = SignB
        ? $signed({DataInB0[8], DataInB0}) : $signed({1'b0, DataInB0});
    wire signed [9:0] a9_hi = SignA
        ? $signed({DataInA1[8], DataInA1}) : $signed({1'b0, DataInA1});
    wire signed [9:0] b9_hi = SignB
        ? $signed({DataInB1[8], DataInB1}) : $signed({1'b0, DataInB1});

    wire signed [37:0] product18_full = a18 * b18;
    wire signed [19:0] product9_lo_full = a9_lo * b9_lo;
    wire signed [19:0] product9_hi_full = a9_hi * b9_hi;
    wire [35:0] product18 = product18_full[35:0];
    wire [17:0] product9_lo = product9_lo_full[17:0];
    wire [17:0] product9_hi = product9_hi_full[17:0];
    wire [35:0] product = MULT_MODE ? {product9_hi, product9_lo} : product18;

    /* All register-control parameters are zero in this design. Keeping these
       ports in the model makes accidental primitive-interface drift visible. */
    wire unused = &{1'b0, Clk, ClkEn, AsyncReset, PORTA_INREG0,
                    PORTA_INREG1, PORTB_INREG0, PORTB_INREG1, SIGNA_REG,
                    SIGNB_REG, OUTREG0, OUTREG1};
    assign DataOut0 = product[17:0];
    assign DataOut1 = product[35:18];
endmodule
