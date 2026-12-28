* 370 uH ferrite loopstick, J310 follower, and midscale-biased ADC pin.
* The single-cell battery connects directly to the RF drain.
.param L_LOOP=370u R_LOOP=30
* Use 1k at the source. The blocker and IP3 decks step it for comparison.
.param V_BAT=3.7 R_SOURCE=1k C_ADC_PIN=10p

* Each deck drives emf. Rcoil approximates winding and ferrite loss.
Rcoil emf winding {R_LOOP}
Lcoil winding loopstick {L_LOOP}

Vbattery drain 0 {V_BAT}
Crf drain 0 100n
Cinput loopstick coupled_gate 1n
RgateStop coupled_gate gate 1k
Rgate gate 0 1Meg
Jbuffer drain gate source J310
Rsource source 0 {R_SOURCE}

Vanalog vdda 0 3.3
RbiasTop vdda bias 10k
RbiasBottom bias 0 10k
Cbias bias 0 100n
Coutput source adc 100n
Rreturn adc bias 100k
Cadc adc 0 {C_ADC_PIN}

* Linear Systems J310 model from LTspice's standard.jft, embedded for portability.
.model J310 NJF(Beta=3.384m Betatce=-0.5 Vto=-3.409 Vtotc=-2.5m
+ Lambda=17m Is=193.9f Xti=3 Isr=1881f Nr=2 Alpha=7.533u N=1
+ Rd=1 Rs=1 Cgd=6.2p Cgs=6.2p Fc=0.5 Vk=74.1 M=465m Pb=1
+ Kf=46340f Af=1 Mfg=Linear_Systems)
