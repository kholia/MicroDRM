`timescale 1ns/1ps

module s3_link_tb;
    reg clk = 0;
    always #16.276 clk = ~clk;
    reg rst = 1;
    reg [9:0] adc_data = 512;
    reg adc_otr = 0;
    reg ready = 0;
    wire ncs, sck, mosi;

    ms9280_2k_s3 dut (
        .clk(clk), .rst(rst), .adc_data(adc_data), .adc_otr(adc_otr),
        .spi_ready(ready), .spi_ncs(ncs), .spi_sck(sck), .spi_data(mosi)
    );

    // The DDC alone is the reference. Wait the same two ADC clocks as the
    // bridge's reset synchronizer before accepting samples.
    reg [1:0] reference_reset = 2'b11;
    always @(posedge clk)
        reference_reset <= rst ? 2'b11 : {reference_reset[0], 1'b0};
    wire [15:0] ref_i, ref_q;
    wire ref_valid, ref_otr;
    ms9280_2k_probe reference_ddc (
        .clk(clk), .rst(reference_reset[1]), .adc_data(adc_data), .adc_otr(adc_otr),
        .i_out(ref_i), .q_out(ref_q), .out_valid(ref_valid), .out_otr(ref_otr)
    );

    integer adc_cycle = 0;
    real phase;
    always @(negedge clk) begin
        if (!rst) begin
            phase = 6.283185307179586 * adc_cycle / 30720000.0;
            adc_data <= 512 + $rtoi(160 * $sin(7683000 * phase) +
                                   65 * $sin(7674000 * phase));
            adc_otr <= adc_cycle == 37000;
            adc_cycle <= adc_cycle + 1;
        end
    end

    integer reference, received;
    integer reference_pairs = 0;
    integer credits = 0;
    integer packets = 0;
    integer bits = 0;
    reg [7:0] spi_byte;

    always @(posedge clk) begin
        if (!reference_reset[1] && ref_valid) begin
            $fwrite(reference, "%c%c%c%c%c", {7'b0, ref_otr},
                    ref_i[15:8], ref_i[7:0], ref_q[15:8], ref_q[7:0]);
            reference_pairs = reference_pairs + 1;
        end
    end

    always @(negedge ncs) begin
        if (!rst && credits <= packets)
            $fatal(1, "FPGA sent a packet without an armed descriptor");
        bits = 0;
        spi_byte = 0;
    end

    always @(posedge sck) begin
        if (ncs !== 1'b0)
            $fatal(1, "SPI clock edge while CS was inactive");
        spi_byte = {spi_byte[6:0], mosi};
        bits = bits + 1;
        if ((bits % 8) == 0)
            $fwrite(received, "%c", spi_byte);
    end

    always @(posedge ncs) begin
        if (!rst) begin
            if (bits != 136 * 8 || sck !== 1'b0)
                $fatal(1, "Incorrect SPI end timing, bits=%d", bits);
            packets = packets + 1;
        end
    end

    task receive_packet;
        begin
            @(negedge clk);
            credits = credits + 1;
            ready = !ready;
            @(negedge ncs);
            @(posedge ncs);
        end
    endtask

    initial begin
        reference = $fopen("expected_iq.bin", "wb");
        received = $fopen("spi_iq.bin", "wb");
        if (!reference || !received)
            $fatal(1, "Could not open test captures");
        repeat (16) @(negedge clk);
        rst = 0;
        repeat (2) receive_packet;
        // Leave both FPGA buffers full long enough to drop complete blocks.
        wait (reference_pairs >= 7 * 32 + 1);
        repeat (10) receive_packet;
        @(negedge clk);
        $fclose(reference);
        $fclose(received);
        $display("Captured %0d FPGA SPI packets and %0d reference I/Q pairs", packets, reference_pairs);
        $finish;
    end

    initial begin
        #20000000;
        $fatal(1, "Timed out waiting for FPGA packets");
    end
endmodule
