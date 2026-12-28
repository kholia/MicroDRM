# DongleSDR Rev A enclosure

The board is **35.33 × 19.50 mm** with **R1.5 mm** corners. The printed shell is **43.37 × 24.20 × 11.90 mm**, measured without the protruding SMA. The USB-C receptacle is flush with the shell face. The PCB edge is visible through the relief at the front seam.

| File | Use |
| --- | --- |
| [PCB STEP](DongleSDR-PCB.step) | KiCad board substrate and holes, centered in X/Y |
| [SolidCraft design](DongleSDR-Enclosure.sc) | Editable base and lid, with the imported PCB and USB-C fit references |
| [Enclosure STEP](DongleSDR-Enclosure.step) | Base and lid in their assembled positions |
| [Base 3MF](DongleSDR-Base.3mf) · [Lid 3MF](DongleSDR-Lid.3mf) | Print each half with its outside face on the build plate |
| [Assembly preview](DongleSDR-Enclosure.png) | Flush USB-C face and rear fasteners |

## Assembly

1. Print both halves and fit two **M3 × 3 mm short brass heat-set inserts** at the SMA end. The base has **Ø4.00 × 4.00 mm** pockets in **Ø7.20 mm** bosses. Check the insert fit on a test print. Adjust `insert_d` or `insert_depth` in SolidCraft for other inserts. [CNC Kitchen insert dimensions](https://cnckitchen.com/s/CNCKitchen_Heat-Set-Insert-Dimensions-and-Design-Guidelines.pdf)
2. Lower the PCB onto the four base ledges. Lower the lid with it offset about **1.75 mm toward the SMA**, then slide it toward USB-C to engage the two front tabs. The keepers leave **0.20 mm above the nominal board stackup**, and the long side walls allow **0.35 mm per side**.
3. Fit two **M3 × 8 mm button-head screws** in the **Ø3.40 mm** through holes and **Ø6.10 × 2.10 mm** head recesses. To reach J3, unplug both cables, remove the screws, slide the lid toward the SMA and lift it.

The USB opening is **10 × 5.25 mm** and the SMA opening is **12 × 8 mm**. The SMA in the SolidCraft file is a conservative clearance envelope based on the Molex drawing. Confirm the fit with the selected plugs and a printed prototype. [Molex 73251-2120 drawing](https://www.molex.com/content/dam/molex/molex-dot-com/products/automated/en-us/salesdrawingpdf/732/73251/732512120_sd.pdf)

## Verification and re-export

KiCad DRC and schematic parity passed after rounding the corners. The USB receptacle and the front enclosure face share the same CAD plane. SolidCraft found no unintended overlap with the fit references, and the lid cleared the base and electronics in 14 sampled removal positions. The bare-board removal path cleared the base. Changing the side allowance from 0.35 to 0.45 mm rebuilt both halves without error, widening the case by 0.20 mm. Both print meshes passed the closed-edge check.

For the top-side assembly layout, SolidCraft checked the new and relocated parts against the closed shell. The closest clearance was **0.35 mm**, including the TCXO at its maximum package dimensions. The PCB substrate geometry matches the existing STEP reference.

To regenerate the board substrate STEP from `DongleSDR/HW` with the same origin:

```sh
kicad-cli pcb export step --board-only --user-origin 66.24x49.75mm \
  -o Mechanical/DongleSDR-PCB.step DongleSDR.kicad_pcb
```
