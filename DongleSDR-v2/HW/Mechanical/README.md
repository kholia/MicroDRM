# DongleSDR-v2 enclosure

The two-piece shell is **61.5 × 31.3 × 14.4 mm** without the protruding SMA. The USB-C receptacle sits flush with the front face, and the SMA connector has about 5.2 mm of projection beyond the rear face. The carrier has no enclosure mounting screws. Four ledges support its edges and the lid's keepers hold it down.

| File | Use |
| --- | --- |
| [Editable SolidCraft design](DongleSDR-v2-Enclosure.sc) | Base, lid, and embedded PCB fit reference |
| [Enclosure STEP](DongleSDR-v2-Enclosure.step) | Base and lid in their installed positions |
| [Base 3MF](DongleSDR-v2-Base.3mf) · [Lid 3MF](DongleSDR-v2-Lid.3mf) | Print parts with their exterior faces on the build plate |
| [Closed enclosure preview](DongleSDR-v2-Enclosure.png) · [USB-end retainers](DongleSDR-v2-Front-retainers.png) · [Berg strip assembly preview](DongleSDR-v2-Assembly.png) | Exterior, reinforced tabs, and PCB mounting |

The USB-end retaining tabs are **1.42 mm thick × 2.18 mm wide**, with **R0.35 mm** heels and braces into the lid sidewalls. The base receivers have **1.21 mm** of material above the slots. The slots allow **0.16 mm** of vertical clearance on each side. The SolidCraft design exposes `FrontTabThickness`, `FrontTabWidth`, and `FrontTabVerticalPlay`.

## Assembly and service

1. Print both halves. Fit two **M3 × 3 mm short brass heat-set inserts** into the SMA-end bosses. The pilot pockets are **Ø4.00 × 4.40 mm** in **Ø7.20 mm** bosses. Check the press fit with the insert you intend to use. The editable design exposes `InsertDia` and `InsertDepth`.
2. Seat the USB end of the assembled board under the front catches with the SMA end raised. Slide the board about **6 mm toward USB-C** until the front edge reaches the face, then lower the SMA end onto the ledges. For removal, tip the SMA end up about **8 mm**, slide the board toward the SMA end, and lift it clear.
3. Lower the lid with it offset **2.05 mm toward the SMA**, then slide it toward USB-C so the front tabs engage. Fit two **M3 × 8 mm button-head screws**. The lid uses **Ø3.40 mm** through holes and **Ø6.20 × 2.10 mm** head recesses.
4. For BOOT, reset, or module access, unplug the cables and remove both screws. Slide the lid toward the SMA, then lift it.
5. To change the SMA bias setting, remove the lid and tip the SMA end of the PCB up about **8 mm**. Slide the 2.54 mm cap straight onto or off **JP1**. Return the PCB to its ledges before closing the case.

Keep the roof and floor flat in the slicer. Check the sliced overhangs at the front tabs and receivers for local support. The connector openings and module height are checked against the assembly STEP. Confirm tab, cable, and insert fit on the first print.

## Verification and re-export

SolidCraft found no interference between the rev 1.5 carrier and either enclosure half with the bias cap installed and the 3 mm tall Sunlord choke fitted. The print meshes passed a closed-edge check. The original service-path test sampled 11 lid removal positions, 21 PCB tilt, slide, and lift positions, and seven bias cap removal positions with the PCB tipped up.

The SolidCraft timeline embeds the current [assembled carrier STEP](../DongleSDR-v2.step) as **DongleSDR-v2 PCB**, including the fitted shunt and four Berg strips. To export the carrier STEP again, run this command from `DongleSDR-v2/HW`.

```sh
kicad-cli pcb export step --force --user-origin 68x50mm \
  -o DongleSDR-v2.step DongleSDR-v2.kicad_pcb
```
