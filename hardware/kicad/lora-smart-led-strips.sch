EESchema Schematic File Version 2
LIBS:power
LIBS:device
LIBS:transistors
LIBS:conn
LIBS:linear
LIBS:regul
LIBS:74xx
LIBS:cmos4000
LIBS:adc-dac
LIBS:memory
LIBS:xilinx
LIBS:microcontrollers
LIBS:dsp
LIBS:microchip
LIBS:analog_switches
LIBS:motorola
LIBS:texas
LIBS:intel
LIBS:audio
LIBS:interface
LIBS:digital-audio
LIBS:philips
LIBS:display
LIBS:cypress
LIBS:siliconi
LIBS:opto
LIBS:atmel
LIBS:contrib
LIBS:valves
LIBS:lora-smart-led-strips-cache
EELAYER 25 0
EELAYER END
$Descr A4 11693 8268
encoding utf-8
Sheet 1 1
Title "C4000 PR -ESP NQN  Rev D4.2"
Date "2026-11-13"
Rev "V2.3.1.D4.2"
Comp "RGB LIGHT"
Comment1 "11 61644064"
Comment2 "Norberto Molinari"
Comment3 "Circuito COLUMNAS 4000 PR D4.2"
Comment4 "PCB 00- PR FIN_2"
$EndDescr
Wire Bus Line
	9650 3850 10750 3850
Wire Bus Line
	9900 4900 9900 5300
Wire Bus Line
	10550 4900 10550 5300
Text Notes 9750 4500 0    60   ~ 12
Modulo Ster Down \nInp: 12 Vcc\nOut:  5 Vcc
$Comp
L GND #PWR02
U 1 1 6963A182
P 10850 3500
F 0 "#PWR02" H 10850 3250 50  0001 C CNN
F 1 "GND" H 10850 3350 50  0000 C CNN
F 2 "" H 10850 3500 60  0000 C CNN
F 3 "" H 10850 3500 60  0000 C CNN
	1    10850 3500
	1    0    0    -1  
$EndComp
Text GLabel 8750 2650 0    60   Input ~ 12
5Vcc
Wire Wire Line
	9950 3450 10850 3450
Wire Wire Line
	10850 3450 10850 3500
$Comp
L GND #PWR03
U 1 1 6963A443
P 10550 5350
F 0 "#PWR03" H 10550 5100 50  0001 C CNN
F 1 "GND" H 10550 5200 50  0000 C CNN
F 2 "" H 10550 5350 60  0000 C CNN
F 3 "" H 10550 5350 60  0000 C CNN
	1    10550 5350
	1    0    0    -1  
$EndComp
$Comp
L C C1
U 1 1 6963A57E
P 8450 3000
F 0 "C1" H 8475 3100 50  0000 L CNN
F 1 "0,1" H 8475 2900 50  0000 L CNN
F 2 "" H 8488 2850 30  0000 C CNN
F 3 "" H 8450 3000 60  0000 C CNN
	1    8450 3000
	1    0    0    -1  
$EndComp
$Comp
L GND #PWR04
U 1 1 6963A668
P 8450 3400
F 0 "#PWR04" H 8450 3150 50  0001 C CNN
F 1 "GND" H 8450 3250 50  0000 C CNN
F 2 "" H 8450 3400 60  0000 C CNN
F 3 "" H 8450 3400 60  0000 C CNN
	1    8450 3400
	1    0    0    -1  
$EndComp
Wire Bus Line
	2200 2450 2200 2250
Wire Bus Line
	2400 2450 2400 2250
Connection ~ 2400 2250
Connection ~ 2200 2250
Text Notes 2850 3650 1    60   ~ 12
AND BK A7670 A o SA
Text GLabel 2600 2200 1    60   Input ~ 12
ANT.GPS
Text Notes 1900 2700 0    60   ~ 12
GND
Text Notes 1900 2850 0    60   ~ 12
RX RS232
Text Notes 1900 3050 0    60   ~ 12
TX RS232
Text Notes 2600 2700 0    60   ~ 12
ANT
Text Notes 2100 2600 0    60   ~ 12
VCC
Text Notes 2350 2600 0    60   ~ 12
GND
$Comp
L C C3
U 1 1 6965628D
P 1900 2000
F 0 "C3" H 1925 2100 50  0000 L CNB
F 1 "0,1" H 1925 1900 50  0000 L CNN
F 2 "" H 1938 1850 30  0000 C CNN
F 3 "" H 1900 2000 60  0000 C CNN
	1    1900 2000
	1    0    0    -1  
$EndComp
Wire Wire Line
	1700 1850 2200 1850
Connection ~ 2200 1850
$Comp
L GND #PWR06
U 1 1 6965646B
P 1900 2250
F 0 "#PWR06" H 1900 2000 50  0001 C CNN
F 1 "GND" H 1900 2100 50  0000 C CNN
F 2 "" H 1900 2250 60  0000 C CNN
F 3 "" H 1900 2250 60  0000 C CNN
	1    1900 2250
	1    0    0    -1  
$EndComp
Wire Wire Line
	1900 2250 1900 2150
Text GLabel 10550 3300 2    60   Input ~ 12
GND
Text GLabel 5500 3000 0    60   Input ~ 12
3V3-NU
Wire Bus Line
	10750 3850 10750 4900
Wire Bus Line
	10750 4900 9650 4900
Wire Bus Line
	9650 4900 9650 3850
Text Notes 9700 4000 0    60   ~ 12
Ml1584 Fijo5 Vcc 3A
$Comp
L CP C8
U 1 1 6965B213
P 5800 1500
F 0 "C8" H 5825 1600 50  0000 L CNB
F 1 "1000uFX25Vcc" H 5700 1750 50  0000 L CNN
F 2 "" H 5838 1350 30  0000 C CNN
F 3 "" H 5800 1500 60  0000 C CNN
	1    5800 1500
	1    0    0    -1  
$EndComp
$Comp
L GND #PWR09
U 1 1 6965BE27
P 5800 1650
F 0 "#PWR09" H 5800 1400 50  0001 C CNN
F 1 "GND" H 5800 1500 50  0000 C CNN
F 2 "" H 5800 1650 60  0000 C CNN
F 3 "" H 5800 1650 60  0000 C CNN
	1    5800 1650
	1    0    0    -1  
$EndComp
Wire Wire Line
	2200 1850 2200 2250
Connection ~ 1900 1850
Text GLabel 2400 2050 1    60   Input ~ 12
GND
Wire Wire Line
	2400 2250 2400 2050
$Comp
L R_Small R3
U 1 1 698CE2D5
P 4150 4100
F 0 "R3" H 4000 4150 50  0000 L CNB
F 1 "68" H 4000 4050 50  0000 L CNN
F 2 "" H 4150 4100 60  0000 C CNN
F 3 "" H 4150 4100 60  0000 C CNN
	1    4150 4100
	0    1    1    0   
$EndComp
$Comp
L R_Small R4
U 1 1 698CE44C
P 4150 4350
F 0 "R4" H 4000 4400 50  0000 L CNB
F 1 "68" H 4000 4300 50  0000 L CNN
F 2 "" H 4150 4350 60  0000 C CNN
F 3 "" H 4150 4350 60  0000 C CNN
	1    4150 4350
	0    1    1    0   
$EndComp
$Comp
L R_Small R5
U 1 1 698CE48F
P 4150 4600
F 0 "R5" H 4000 4650 50  0000 L CNB
F 1 "68" H 4000 4550 50  0000 L CNN
F 2 "" H 4150 4600 60  0000 C CNN
F 3 "" H 4150 4600 60  0000 C CNN
	1    4150 4600
	0    1    1    0   
$EndComp
Text GLabel 4050 2100 0    60   Input ~ 12
salida1
Text GLabel 4050 2750 0    60   Input ~ 12
salida2
Text Notes 2950 800  0    178  ~ 36
CIRCUITO NQN  ESP MOD NOV-26-2.3.1.D4.2
$Comp
L TEMPLATE J9
U 1 1 699F4333
P 8850 2550
F 0 "J9" V 9100 2450 50  0000 L BNN
F 1 "PAD9" V 9050 2550 50  0001 L BNN
F 2 "" H 8850 2550 60  0000 C CNN
F 3 "" H 8850 2550 60  0000 C CNN
	1    8850 2550
	0    1    1    0   
$EndComp
Connection ~ 8850 2850
$Comp
L TEMPLATE J?
U 1 1 69A01332
P 4500 3700
F 0 "J?" V 4700 3950 50  0001 L BNN
F 1 "PAD 22" V 4700 3700 50  0001 L BNN
F 2 "" H 4500 3700 60  0000 C CNN
F 3 "" H 4500 3700 60  0000 C CNN
	1    4500 3700
	0    -1   -1   0   
$EndComp
$Comp
L TEMPLATE J?
U 1 1 69A01429
P 4500 3500
F 0 "J?" V 4700 3750 50  0001 L BNN
F 1 "PAD 21" V 4700 3500 50  0001 L BNN
F 2 "" H 4500 3500 60  0000 C CNN
F 3 "" H 4500 3500 60  0000 C CNN
	1    4500 3500
	0    -1   -1   0   
$EndComp
$Comp
L TEMPLATE J?
U 1 1 69A014B7
P 4500 3300
F 0 "J?" V 4700 3550 50  0001 L BNN
F 1 "PAD 20" V 4700 3300 50  0001 L BNN
F 2 "" H 4500 3300 60  0000 C CNN
F 3 "" H 4500 3300 60  0000 C CNN
	1    4500 3300
	0    -1   -1   0   
$EndComp
$Comp
L TEMPLATE J?
U 1 1 69A0165E
P 4500 3000
F 0 "J?" V 4700 3300 50  0001 L BNN
F 1 "PAD 19" V 4700 3000 50  0001 L BNN
F 2 "" H 4500 3000 60  0000 C CNN
F 3 "" H 4500 3000 60  0000 C CNN
	1    4500 3000
	0    -1   -1   0   
$EndComp
$Comp
L TEMPLATE J?
U 1 1 69A01664
P 4500 2800
F 0 "J?" V 4700 3100 50  0001 L BNN
F 1 "PAD18" V 4700 2800 50  0001 L BNN
F 2 "" H 4500 2800 60  0000 C CNN
F 3 "" H 4500 2800 60  0000 C CNN
	1    4500 2800
	0    -1   -1   0   
$EndComp
$Comp
L TEMPLATE J?
U 1 1 69A0166A
P 4500 2600
F 0 "J?" V 4700 2900 50  0001 L BNN
F 1 "PAD 17" V 4700 2600 50  0001 L BNN
F 2 "" H 4500 2600 60  0000 C CNN
F 3 "" H 4500 2600 60  0000 C CNN
	1    4500 2600
	0    -1   -1   0   
$EndComp
$Comp
L TEMPLATE J?
U 1 1 69A01DC2
P 4500 2350
F 0 "J?" V 4700 2650 50  0001 L BNN
F 1 "PAD 16" V 4700 2350 50  0001 L BNN
F 2 "" H 4500 2350 60  0000 C CNN
F 3 "" H 4500 2350 60  0000 C CNN
	1    4500 2350
	0    -1   -1   0   
$EndComp
$Comp
L TEMPLATE J?
U 1 1 69A01DC8
P 4500 2150
F 0 "J?" V 4700 2450 50  0001 L BNN
F 1 "PAD 15" V 4700 2150 50  0001 L BNN
F 2 "" H 4500 2150 60  0000 C CNN
F 3 "" H 4500 2150 60  0000 C CNN
	1    4500 2150
	0    -1   -1   0   
$EndComp
$Comp
L TEMPLATE J?
U 1 1 69A01DCE
P 4500 1950
F 0 "J?" V 4700 2250 50  0001 L BNN
F 1 "PAD 14" V 4700 1950 50  0001 L BNN
F 2 "" H 4500 1950 60  0000 C CNN
F 3 "" H 4500 1950 60  0000 C CNN
	1    4500 1950
	0    -1   -1   0   
$EndComp
Wire Wire Line
	4500 2050 4500 2200
Wire Wire Line
	4500 2850 4500 2700
Wire Wire Line
	4500 3400 4500 3550
Wire Wire Line
	4500 1850 4500 1950
Wire Wire Line
	4500 1950 4750 1950
Wire Wire Line
	4500 2500 4500 2600
Wire Wire Line
	4500 2600 4750 2600
Wire Wire Line
	4500 3300 4500 3200
Wire Wire Line
	4750 3300 4500 3300
Wire Wire Line
	4500 1300 6250 1300
Connection ~ 4750 1950
Text GLabel 6250 1300 2    60   Input ~ 12
12vcc
Wire Wire Line
	4500 2250 4500 2350
Wire Wire Line
	5000 1700 5000 3750
Wire Wire Line
	4500 2900 4500 3000
Wire Wire Line
	4500 3000 5000 3000
Connection ~ 5000 3000
Wire Wire Line
	4500 3600 4500 3700
Text GLabel 9650 5300 0    60   Input ~ 12
12vcc
Wire Wire Line
	5800 1350 5800 1300
Connection ~ 5800 1300
Wire Bus Line
	8650 5700 8650 6150
Wire Bus Line
	8650 6150 9800 6150
Wire Bus Line
	9800 6150 9800 5700
Wire Bus Line
	9800 5700 8650 5700
Wire Bus Line
	8400 5800 8650 5800
Wire Bus Line
	8400 6050 8650 6050
Wire Bus Line
	9800 5800 10000 5800
Text GLabel 10000 5800 2    60   Input ~ 12
LINEA
Text GLabel 9900 6050 2    60   Input ~ 12
NEUTRO
Text GLabel 9950 6300 2    60   Input ~ 12
TIERRA
Wire Bus Line
	9900 6050 9800 6050
Wire Bus Line
	9950 6300 9700 6300
Wire Bus Line
	9700 6300 9700 6150
Text GLabel 10650 5300 2    60   Input ~ 12
GND
Text GLabel 8400 6050 0    60   Input ~ 12
GND
Text Notes 8850 6050 0    60   ~ 12
Fuente Switching\n12 Vcc 21 A \nSlim
Wire Bus Line
	1850 2450 2900 2450
Wire Bus Line
	1850 2650 1650 2650
Wire Bus Line
	1850 2850 1650 2850
Wire Bus Line
	1850 3050 1650 3050
Connection ~ 1650 2650
Connection ~ 1650 2850
Connection ~ 1650 3050
$Comp
L TEMPLATE J23
U 1 1 69A7080D
P 10400 3300
F 0 "J23" V 10350 3450 50  0000 L BNN
F 1 "PAD 23" V 10600 3300 50  0001 L BNN
F 2 "" H 10400 3300 60  0000 C CNN
F 3 "" H 10400 3300 60  0000 C CNN
	1    10400 3300
	0    -1   -1   0   
$EndComp
$Comp
L C C5
U 1 1 69B5A6C1
P 6100 1450
F 0 "C5" H 6125 1550 50  0000 L CNB
F 1 "0,1" H 6125 1350 50  0000 L CNN
F 2 "" H 6138 1300 30  0000 C CNN
F 3 "" H 6100 1450 60  0000 C CNN
	1    6100 1450
	1    0    0    -1  
$EndComp
$Comp
L GND #PWR016
U 1 1 69B5B1B7
P 6100 1600
F 0 "#PWR016" H 6100 1350 50  0001 C CNN
F 1 "GND" H 6100 1450 50  0000 C CNN
F 2 "" H 6100 1600 60  0000 C CNN
F 3 "" H 6100 1600 60  0000 C CNN
	1    6100 1600
	1    0    0    -1  
$EndComp
Connection ~ 6100 1300
Wire Wire Line
	1250 2850 1650 2850
Connection ~ 8850 2650
Text Notes 2000 3600 0    60   ~ 12
M2
Text Notes 9800 4800 0    60   ~ 12
M1
Text Notes 3450 3450 1    60   ~ 12
En las 3/4 salidas para las tiras \nled WS se debera colocar conectores \nJST 3 pines Macho
Text Notes 1150 7550 0    60   ~ 12
2) Las Salidas para la tension Aux de las \nTiras led de 12 Vcc se colocaran conectores\nTipo Plug HEMBRA
Text Notes 2000 3300 0    60   ~ 12
ZOCALO
Text Notes 10100 4750 0    60   ~ 12
MONTAR
Wire Wire Line
	8450 3150 8450 3400
Connection ~ 8450 2850
Wire Wire Line
	1650 2150 1650 2650
$Comp
L CONN_01X19 P1
U 1 1 69EB35C1
P 6150 4700
F 0 "P1" H 6150 5700 50  0000 C CNN
F 1 "ESP32 S" H 6350 5900 50  0000 C CNN
F 2 "" H 6150 4700 60  0000 C CNN
F 3 "" H 6150 4700 60  0000 C CNN
	1    6150 4700
	1    0    0    -1  
$EndComp
$Comp
L CONN_01X19 P2
U 1 1 69EB366C
P 6650 4700
F 0 "P2" H 6650 5700 50  0000 C CNN
F 1 "NODEMCU V1.1" H 6450 3500 50  0000 C CNN
F 2 "" H 6650 4700 60  0000 C CNN
F 3 "" H 6650 4700 60  0000 C CNN
	1    6650 4700
	-1   0    0    1   
$EndComp
Wire Bus Line
	6200 3600 6200 5750
Wire Bus Line
	6200 5750 6600 5750
Wire Bus Line
	6600 5750 6600 3600
Wire Bus Line
	6600 3600 6200 3600
Text Notes 6300 5750 0    60   ~ 0
USB
Text Notes 6200 3800 0    60   ~ 0
3V3
Text Notes 6200 5650 0    60   ~ 0
5V
Text Notes 6200 5150 0    60   ~ 0
GND
Text Notes 6200 5050 0    60   ~ 0
IO12
Text Notes 6200 4950 0    60   ~ 0
IO14
Text Notes 6200 4850 0    60   ~ 0
IO27
Text Notes 6400 4050 0    60   ~ 0
SCL
Text Notes 6400 4350 0    60   ~ 0
SDA
Text Notes 6500 3850 0    60   ~ 0
G
Text Notes 6350 3950 0    60   ~ 0
MOSI
Text Notes 6500 4450 0    60   ~ 0
G
Text Notes 6400 4550 0    60   ~ 0
MISO
Text Notes 6400 4650 0    60   ~ 0
SCK
Text Notes 6450 4750 0    60   ~ 0
SS
Text Notes 6450 4850 0    60   ~ 0
TX
Text Notes 6450 4950 0    60   ~ 0
RX
Text Notes 6450 5050 0    60   ~ 0
IO4
Text Notes 6450 5150 0    60   ~ 0
IO0
Text GLabel 4800 5600 0    60   Input ~ 12
5Vcc
Wire Wire Line
	5950 5600 5800 5600
Wire Wire Line
	6850 3800 8750 3800
Wire Wire Line
	5950 3000 5950 3800
Wire Bus Line
	6300 5750 6300 5650
Wire Bus Line
	6300 5650 6500 5650
Wire Bus Line
	6500 5650 6500 5750
$Comp
L C C6
U 1 1 69EA8EA1
P 5650 3200
F 0 "C6" H 5400 3200 50  0000 L CNB
F 1 "0,1" H 5675 3100 50  0000 L CNN
F 2 "" H 5688 3050 30  0000 C CNN
F 3 "" H 5650 3200 60  0000 C CNN
	1    5650 3200
	1    0    0    -1  
$EndComp
Wire Wire Line
	5650 3350 5650 3400
Connection ~ 5650 3400
Wire Wire Line
	5500 3000 5950 3000
Wire Wire Line
	5650 3000 5650 3050
Text GLabel 4050 3450 0    60   Input ~ 12
salida3
Text Notes 750  2600 0    99   ~ 20
GSM/GRPS
Text Notes 6200 5550 0    60   ~ 0
IO11
Text Notes 6200 5450 0    60   ~ 0
IO10
Text Notes 6200 5350 0    60   ~ 0
IO9
Text Notes 6200 5250 0    60   ~ 0
IO13
Wire Wire Line
	5100 5100 5950 5100
Text Notes 6200 4750 0    60   ~ 0
IO26
Text GLabel 1250 3050 0    60   Input ~ 12
TXA7670
Text GLabel 1250 2850 0    60   Input ~ 12
RXA7670
Text Notes 6200 3900 0    60   ~ 0
EN
Text Notes 6200 4000 0    60   ~ 0
AD0
Text Notes 6200 4100 0    60   ~ 0
AD3
Text Notes 6200 4200 0    60   ~ 0
IO34
Text Notes 6200 4300 0    60   ~ 0
IO35
Text Notes 6200 4400 0    60   ~ 0
IO32
Text Notes 6200 4500 0    60   ~ 0
IO33
Text Notes 6200 4600 0    60   ~ 0
IO25
Text Notes 6400 4150 0    60   ~ 0
TX0
Text Notes 6400 4250 0    60   ~ 0
RX0
Text Notes 6450 5650 0    60   ~ 0
IO6
Text Notes 6450 5550 0    60   ~ 0
IO7
Text Notes 6450 5450 0    60   ~ 0
IO8
Text Notes 6400 5350 0    60   ~ 0
IO15
Text Notes 6450 5250 0    60   ~ 0
IO2
Text GLabel 5600 3700 0    60   Input ~ 12
RST/EN
Wire Bus Line
	10450 3850 10450 3450
$Comp
L GND #PWR?
U 1 1 6A42F6F0
P 5100 5100
F 0 "#PWR?" H 5100 4850 50  0001 C CNN
F 1 "GND" H 5100 4950 50  0000 C CNN
F 2 "" H 5100 5100 60  0000 C CNN
F 3 "" H 5100 5100 60  0000 C CNN
	1    5100 5100
	1    0    0    -1  
$EndComp
Text GLabel 7050 4500 2    60   Input ~ 12
TXESP32
Text GLabel 7550 4600 2    60   Input ~ 12
RXESP32
Text Notes 1800 1100 0    60   ~ 0
IC2
Text Notes 2300 950  0    60   ~ 12
MC34164-5
Wire Wire Line
	6850 4500 7050 4500
Wire Wire Line
	6850 4600 7550 4600
Wire Wire Line
	4500 4600 5950 4600
Wire Wire Line
	4400 4700 5950 4700
Wire Wire Line
	4300 4800 5950 4800
Text GLabel 7150 5300 2    60   Input ~ 12
CS-LORA
Wire Wire Line
	6850 3900 7000 3900
Text GLabel 1250 3600 0    60   Input ~ 12
RESET-MODEM
Wire Wire Line
	6850 4400 8100 4400
Text Notes 6850 5650 0    60   ~ 0
20
Text Notes 6850 5550 0    60   ~ 0
21
Text Notes 6850 5450 0    60   ~ 0
22
Text Notes 6850 5350 0    60   ~ 0
23
Text Notes 6850 5250 0    60   ~ 0
24
Text Notes 6850 5150 0    60   ~ 0
25
Text Notes 6850 5050 0    60   ~ 0
26
Text Notes 6850 4950 0    60   ~ 0
27
Text Notes 6850 4850 0    60   ~ 0
28
Text Notes 6850 4750 0    60   ~ 0
29
Text Notes 6850 4650 0    60   ~ 0
30
Text Notes 6850 4550 0    60   ~ 0
31
Text Notes 6850 4450 0    60   ~ 0
32
Text Notes 6850 4350 0    60   ~ 0
33
Text Notes 6850 4250 0    60   ~ 0
34
Text Notes 6850 4150 0    60   ~ 0
35
Text Notes 6850 4050 0    60   ~ 0
36
Text Notes 6850 3950 0    60   ~ 0
37
Text Notes 6850 3850 0    60   ~ 0
38
$Comp
L GND #PWR?
U 1 1 6A57845F
P 5950 6800
F 0 "#PWR?" H 5950 6550 50  0001 C CNN
F 1 "GND" H 5950 6650 50  0000 C CNN
F 2 "" H 5950 6800 60  0000 C CNN
F 3 "" H 5950 6800 60  0000 C CNN
	1    5950 6800
	1    0    0    -1  
$EndComp
Wire Wire Line
	5950 6500 5950 6800
Wire Wire Line
	7900 5500 9900 5500
$Comp
L C C2
U 1 1 6A57ADA4
P 5100 5750
F 0 "C2" H 4850 5750 50  0000 L CNB
F 1 "0,1" H 5125 5650 50  0000 L CNN
F 2 "" H 5138 5600 30  0000 C CNN
F 3 "" H 5100 5750 60  0000 C CNN
	1    5100 5750
	1    0    0    -1  
$EndComp
$Comp
L R_Small R2
U 1 1 6A57B21E
P 5350 6200
F 0 "R2" V 5450 5950 50  0000 L CNB
F 1 "2k2" V 5450 6150 50  0000 L CNN
F 2 "" H 5350 6200 60  0000 C CNN
F 3 "" H 5350 6200 60  0000 C CNN
	1    5350 6200
	0    -1   -1   0   
$EndComp
$Comp
L R_Small R1
U 1 1 6A57B285
P 5250 6400
F 0 "R1" H 5400 6300 50  0000 L CNB
F 1 "3k9" H 5350 6400 50  0000 L CNN
F 2 "" H 5250 6400 60  0000 C CNN
F 3 "" H 5250 6400 60  0000 C CNN
	1    5250 6400
	1    0    0    -1  
$EndComp
$Comp
L GND #PWR?
U 1 1 6A57B353
P 5250 6550
F 0 "#PWR?" H 5250 6300 50  0001 C CNN
F 1 "GND" H 5250 6400 50  0000 C CNN
F 2 "" H 5250 6550 60  0000 C CNN
F 3 "" H 5250 6550 60  0000 C CNN
	1    5250 6550
	1    0    0    -1  
$EndComp
Wire Wire Line
	5250 6500 5250 6550
Wire Wire Line
	4700 6500 5250 6500
Wire Wire Line
	5250 6300 5250 6200
Wire Wire Line
	4700 6300 5250 6300
Connection ~ 5250 6300
Connection ~ 5250 6500
Text GLabel 4750 6050 0    60   Input ~ 12
SENSADO-IMAX
Wire Wire Line
	5250 6200 5050 6200
Wire Wire Line
	5050 6200 5050 6150
Wire Wire Line
	5050 6150 4850 6150
Text GLabel 5550 4000 0    60   Input ~ 12
SENSADO-IMAX
Text Notes 6400 6550 0    60   ~ 12
ACS712-20
Text GLabel 850  1850 0    60   Input ~ 12
5Vcc
Wire Wire Line
	5950 3900 5650 3900
Text GLabel 2450 1050 2    60   Input ~ 12
RST/EN
Wire Bus Line
	2000 950  2000 1200
Wire Bus Line
	2000 1200 2250 1200
Wire Bus Line
	2250 1200 2250 950 
Wire Bus Line
	2250 950  2000 950 
Wire Wire Line
	2100 600  2100 950 
Wire Wire Line
	2100 1200 2100 1400
Wire Wire Line
	2250 1050 2450 1050
$Comp
L GND #PWR?
U 1 1 6A62222A
P 2100 1400
F 0 "#PWR?" H 2100 1150 50  0001 C CNN
F 1 "GND" H 2100 1250 50  0000 C CNN
F 2 "" H 2100 1400 60  0000 C CNN
F 3 "" H 2100 1400 60  0000 C CNN
	1    2100 1400
	1    0    0    -1  
$EndComp
Text Notes 1150 6500 0    60   ~ 12
5) La Tension de offset del ACS 712-20 es de 1,6v\n66mV x A
Connection ~ 8450 3250
$Comp
L JUMPER JP2
U 1 1 6A626AD5
P 1400 1850
F 0 "JP2" H 1400 2000 50  0000 C CNN
F 1 "ON-OFF" H 1400 1750 50  0000 C CNN
F 2 "" H 1400 1850 60  0000 C CNN
F 3 "" H 1400 1850 60  0000 C CNN
	1    1400 1850
	1    0    0    -1  
$EndComp
Wire Wire Line
	850  1850 1100 1850
$Comp
L JUMPER JP1
U 1 1 6A628E45
P 5500 5600
F 0 "JP1" H 5500 5750 50  0000 C CNN
F 1 "ON-OFF" H 5500 5500 50  0000 C CNN
F 2 "" H 5500 5600 60  0000 C CNN
F 3 "" H 5500 5600 60  0000 C CNN
	1    5500 5600
	1    0    0    -1  
$EndComp
Wire Wire Line
	4800 5600 5200 5600
Text GLabel 5150 4500 0    60   Input ~ 12
OUT-LUM
$Comp
L Q_NPN_EBC Q1
U 1 1 6A631236
P 1350 5550
F 0 "Q1" H 1650 5600 50  0000 R CNN
F 1 "BC817" H 1850 5700 50  0000 R CNN
F 2 "" H 1550 5650 29  0000 C CNN
F 3 "" H 1350 5550 60  0000 C CNN
	1    1350 5550
	-1   0    0    -1  
$EndComp
$Comp
L GND #PWR?
U 1 1 6A631C28
P 1250 5800
F 0 "#PWR?" H 1250 5550 50  0001 C CNN
F 1 "GND" H 1250 5650 50  0000 C CNN
F 2 "" H 1250 5800 60  0000 C CNN
F 3 "" H 1250 5800 60  0000 C CNN
	1    1250 5800
	1    0    0    -1  
$EndComp
Wire Wire Line
	1250 5750 1250 5800
$Comp
L R_Small R6
U 1 1 6A632240
P 1650 5550
F 0 "R6" V 1750 5500 50  0000 L CNB
F 1 "4K7" V 1550 5450 50  0000 L CNN
F 2 "" H 1650 5550 60  0000 C CNN
F 3 "" H 1650 5550 60  0000 C CNN
	1    1650 5550
	0    1    1    0   
$EndComp
$Comp
L LED LED1
U 1 1 6A632345
P 1250 4650
F 0 "LED1" V 1250 4800 50  0000 C CNN
F 1 "LED ROJO" V 1100 4900 50  0000 C CNN
F 2 "" H 1250 4650 60  0000 C CNN
F 3 "" H 1250 4650 60  0000 C CNN
	1    1250 4650
	0    -1   -1   0   
$EndComp
Wire Wire Line
	1250 4350 1250 4450
Wire Wire Line
	1000 4350 1750 4350
Text GLabel 1000 4350 0    60   Input ~ 12
12vcc
$Comp
L R_Small R7
U 1 1 6A63310E
P 1250 4950
F 0 "R7" H 1280 4970 50  0000 L CNN
F 1 "1K" H 1280 4910 50  0000 L CNN
F 2 "" H 1250 4950 60  0000 C CNN
F 3 "" H 1250 4950 60  0000 C CNN
	1    1250 4950
	-1   0    0    1   
$EndComp
Wire Wire Line
	1250 5050 1250 5350
Wire Wire Line
	1750 5550 2050 5550
Text GLabel 2050 5550 2    60   Input ~ 12
OUT-LUM
Connection ~ 1250 4350
$Comp
L CONN_01X08 M4A
U 1 1 6A63A8DB
P 9050 1400
F 0 "M4A" H 9050 1850 50  0000 C CNB
F 1 "RFM95W" H 9200 900 50  0000 C CNN
F 2 "" H 9050 1400 60  0000 C CNN
F 3 "" H 9050 1400 60  0000 C CNN
	1    9050 1400
	1    0    0    -1  
$EndComp
$Comp
L CONN_01X08 M4B
U 1 1 6A63A9A0
P 9450 1400
F 0 "M4B" H 9450 1850 50  0000 C CNB
F 1 "LORA" H 9650 800 59  0000 C CNB
F 2 "" H 9450 1400 60  0000 C CNN
F 3 "" H 9450 1400 60  0000 C CNN
	1    9450 1400
	-1   0    0    -1  
$EndComp
Wire Bus Line
	9100 1000 9400 1000
Wire Bus Line
	9400 1000 9400 1800
Wire Bus Line
	9400 1800 9100 1800
Wire Bus Line
	9100 1800 9100 1000
Text GLabel 8850 1050 0    60   Input ~ 12
GND
Text GLabel 8550 1150 0    60   Input ~ 12
MISO
Text GLabel 8850 1250 0    60   Input ~ 12
MOSI
Text GLabel 8550 1350 0    60   Input ~ 12
SCKL
Text GLabel 8850 1450 0    60   Input ~ 12
CS
Text GLabel 8550 1550 0    60   Input ~ 12
RST-LORA
Text GLabel 8850 1750 0    60   Input ~ 12
GND
Wire Wire Line
	8850 1150 8550 1150
Wire Wire Line
	8850 1350 8550 1350
Wire Wire Line
	8850 1550 8550 1550
Text GLabel 9800 1350 2    60   Input ~ 12
3V3
Text GLabel 9750 1650 2    60   Input ~ 12
GND
Text GLabel 9750 1900 2    60   Input ~ 12
ANT-LoRa
Wire Wire Line
	9750 1250 9650 1250
Wire Wire Line
	9750 1650 9650 1650
Wire Wire Line
	9650 1750 9700 1750
Wire Wire Line
	9700 1750 9700 2150
Wire Wire Line
	9700 1900 9750 1900
$Comp
L C C10
U 1 1 6A63FC04
P 10400 1500
F 0 "C10" H 10200 1600 50  0000 L CNB
F 1 "0,1" H 10250 1400 50  0000 L CNN
F 2 "" H 10438 1350 30  0000 C CNN
F 3 "" H 10400 1500 60  0000 C CNN
	1    10400 1500
	1    0    0    -1  
$EndComp
$Comp
L GND #PWR?
U 1 1 6A63FCBE
P 10400 1700
F 0 "#PWR?" H 10400 1450 50  0001 C CNN
F 1 "GND" H 10400 1550 50  0000 C CNN
F 2 "" H 10400 1700 60  0000 C CNN
F 3 "" H 10400 1700 60  0000 C CNN
	1    10400 1700
	1    0    0    -1  
$EndComp
Text GLabel 7000 3900 2    60   Input ~ 12
RESET-MODEM
Wire Wire Line
	6850 5300 7150 5300
Text GLabel 5800 5000 0    60   Input ~ 12
MISO-LORA
Wire Wire Line
	5950 5000 5800 5000
Text GLabel 5800 5200 0    60   Input ~ 12
MOSI-LORA
Wire Wire Line
	5800 5200 5950 5200
Wire Wire Line
	5950 4900 5100 4900
Text GLabel 5100 4900 0    60   Input ~ 12
SCLK-LORA
Text GLabel 7750 5200 2    60   Input ~ 12
RST-LORA
Wire Wire Line
	7750 5200 6850 5200
$Comp
L GND #PWR?
U 1 1 6A67694C
P 5650 3400
F 0 "#PWR?" H 5650 3150 50  0001 C CNN
F 1 "GND" H 5650 3250 50  0000 C CNN
F 2 "" H 5650 3400 60  0000 C CNN
F 3 "" H 5650 3400 60  0000 C CNN
	1    5650 3400
	1    0    0    -1  
$EndComp
$Comp
L GND #PWR?
U 1 1 6A6769C3
P 5000 3750
F 0 "#PWR?" H 5000 3500 50  0001 C CNN
F 1 "GND" H 5000 3600 50  0000 C CNN
F 2 "" H 5000 3750 60  0000 C CNN
F 3 "" H 5000 3750 60  0000 C CNN
	1    5000 3750
	1    0    0    -1  
$EndComp
Wire Wire Line
	4500 3650 5000 3650
Connection ~ 4500 3650
$Comp
L CONN_02X04 IC1
U 1 1 6A68E8A8
P 6500 6150
F 0 "IC1" H 6500 6400 50  0000 C CNN
F 1 "SOIC-8" H 6500 5900 50  0000 C CNN
F 2 "" H 6500 4950 60  0000 C CNN
F 3 "" H 6500 4950 60  0000 C CNN
	1    6500 6150
	1    0    0    -1  
$EndComp
Text Notes 6800 6000 0    60   ~ 0
1
Text Notes 6800 6100 0    60   ~ 0
2
Text Notes 6800 6200 0    60   ~ 0
3
Text Notes 6800 6300 0    60   ~ 0
4\n
Text Notes 6150 6000 0    60   ~ 0
8\n
Text Notes 6150 6100 0    60   ~ 0
7\n
Text Notes 6150 6200 0    60   ~ 0
6
Text Notes 6150 6300 0    60   ~ 0
5
Wire Wire Line
	6750 6000 6750 6100
Wire Wire Line
	6750 6200 6750 6300
Connection ~ 6750 6050
Wire Wire Line
	5250 6000 6250 6000
Connection ~ 5250 5600
$Comp
L GND #PWR?
U 1 1 6A690F5D
P 5100 5950
F 0 "#PWR?" H 5100 5700 50  0001 C CNN
F 1 "GND" H 4900 5950 50  0000 C CNN
F 2 "" H 5100 5950 60  0000 C CNN
F 3 "" H 5100 5950 60  0000 C CNN
	1    5100 5950
	1    0    0    -1  
$EndComp
Wire Wire Line
	5100 5900 5100 5950
$Comp
L C C4
U 1 1 6A6912B2
P 5950 6350
F 0 "C4" H 5700 6350 50  0000 L CNN
F 1 "0,1" H 5975 6250 50  0000 L CNN
F 2 "" H 5988 6200 30  0000 C CNN
F 3 "" H 5950 6350 60  0000 C CNN
	1    5950 6350
	1    0    0    -1  
$EndComp
Wire Wire Line
	6250 6200 5950 6200
Wire Wire Line
	6250 6650 6250 6300
Connection ~ 5950 6650
Wire Wire Line
	6250 6650 5950 6650
Text Notes 2300 850  0    60   ~ 12
SO-8
Text Notes 800  5650 0    60   ~ 12
SOT23
Text Notes 6450 3700 0    60   ~ 12
M3
Text Notes 9200 1700 0    60   ~ 12
M4
$Comp
L LED L3
U 1 1 6A6AC31A
P 1200 950
F 0 "L3" V 1250 800 50  0000 C CNB
F 1 "LED ROJO" V 1200 1250 50  0000 C CNN
F 2 "" H 1200 950 60  0000 C CNN
F 3 "" H 1200 950 60  0000 C CNN
	1    1200 950 
	0    -1   -1   0   
$EndComp
$Comp
L R_Small R10
U 1 1 6A6AC3D5
P 1200 1250
F 0 "R10" H 1350 1300 50  0000 L CNN
F 1 "330 OHMS" H 1350 1200 50  0000 L CNN
F 2 "" H 1200 1250 60  0000 C CNN
F 3 "" H 1200 1250 60  0000 C CNN
	1    1200 1250
	1    0    0    -1  
$EndComp
$Comp
L GND #PWR?
U 1 1 6A6AC484
P 1200 1450
F 0 "#PWR?" H 1200 1200 50  0001 C CNN
F 1 "GND" H 1200 1300 50  0000 C CNN
F 2 "" H 1200 1450 60  0000 C CNN
F 3 "" H 1200 1450 60  0000 C CNN
	1    1200 1450
	1    0    0    -1  
$EndComp
Text GLabel 900  600  0    60   Input ~ 12
5Vcc
Wire Wire Line
	900  600  2100 600 
Wire Bus Line
	2900 2450 2900 3700
Wire Bus Line
	2900 3700 1850 3700
Wire Bus Line
	1850 3700 1850 2450
Wire Bus Line
	1900 2450 1950 2450
Connection ~ 5000 3650
Connection ~ 4750 2600
Wire Wire Line
	5150 4500 5950 4500
Text GLabel 4900 4150 0    60   Input ~ 12
AD-IN
Wire Wire Line
	5550 4000 5950 4000
Connection ~ 1200 600 
Connection ~ 1850 3600
Wire Bus Line
	1650 3600 1850 3600
Connection ~ 1650 3600
Wire Wire Line
	1650 3050 1250 3050
Text Notes 2200 3600 0    60   ~ 12
N.C
Text Notes 1300 2100 0    60   ~ 12
N.C
Text Notes 1150 7700 0    60   ~ 12
1) N.C : NO COLOCAR
Text Notes 5450 5850 0    60   ~ 12
N.C
Connection ~ 6750 6200
Wire Wire Line
	5250 5600 5250 6000
Wire Wire Line
	6250 6100 5700 6100
Wire Wire Line
	5700 6100 5700 6200
Wire Wire Line
	5700 6200 5450 6200
Text Notes 9000 3050 0    60   ~ 12
N.C
Text Notes 5750 1200 0    60   ~ 12
N.C
Text GLabel 5500 4400 0    60   Input ~ 12
DIO00
NoConn ~ 5950 5300
NoConn ~ 5950 5400
NoConn ~ 5950 5500
NoConn ~ 6850 5600
NoConn ~ 6850 5500
NoConn ~ 6850 5400
Wire Wire Line
	5650 3900 5650 3700
Wire Wire Line
	5650 3700 5600 3700
Wire Wire Line
	5950 4400 5500 4400
Text GLabel 5800 4200 0    60   Input ~ 12
GPIO34-RX
Text GLabel 5100 4300 0    60   Input ~ 12
GPIO35
Wire Wire Line
	5950 4200 5800 4200
Wire Wire Line
	5100 4300 5950 4300
$Comp
L CONN_01X04 JP4
U 1 1 6A8B5E3D
P 5800 2150
F 0 "JP4" H 5800 2400 50  0000 C CNN
F 1 "EXP.. RS232" V 5900 2150 50  0000 C CNN
F 2 "" H 5800 2150 60  0000 C CNN
F 3 "" H 5800 2150 60  0000 C CNN
	1    5800 2150
	-1   0    0    -1  
$EndComp
Text GLabel 6100 2000 2    60   Input ~ 12
GND
Text GLabel 6800 2100 2    60   Input ~ 12
+5
Text GLabel 6100 2200 2    60   Input ~ 12
GPIO35-TX0
Text GLabel 6400 2350 2    60   Input ~ 12
GPIO34-RX0
Wire Wire Line
	6100 2000 6000 2000
Wire Wire Line
	6100 2200 6000 2200
Wire Wire Line
	6000 2100 6800 2100
Wire Wire Line
	6000 2300 6000 2350
Wire Wire Line
	6000 2350 6400 2350
Text Notes 5750 2450 0    60   ~ 12
N.C
$Comp
L CONN_01X03 P?
U 1 1 6A8B6DC2
P 3150 4950
F 0 "P?" H 3150 5150 50  0001 C CNN
F 1 "AD-AUX" V 3250 4950 50  0000 C CNN
F 2 "" H 3150 4950 60  0000 C CNN
F 3 "" H 3150 4950 60  0000 C CNN
	1    3150 4950
	-1   0    0    1   
$EndComp
Text GLabel 3550 4850 2    60   Input ~ 12
GND
Text GLabel 3850 4950 2    60   Input ~ 12
AD-IN
Text GLabel 3550 5050 2    60   Input ~ 12
+5
Wire Wire Line
	3550 4850 3350 4850
Wire Wire Line
	3850 4950 3350 4950
Wire Wire Line
	3550 5050 3350 5050
Text Notes 3100 5200 0    60   ~ 12
N.C
$Comp
L GND #PWR?
U 1 1 6A8B9FB8
P 8100 4450
F 0 "#PWR?" H 8100 4200 50  0001 C CNN
F 1 "GND" H 8100 4300 50  0000 C CNN
F 2 "" H 8100 4450 60  0000 C CNN
F 3 "" H 8100 4450 60  0000 C CNN
	1    8100 4450
	1    0    0    -1  
$EndComp
Wire Wire Line
	8100 4400 8100 4450
$Comp
L CP C7
U 1 1 6A8BB949
P 8850 3000
F 0 "C7" H 8900 2850 50  0000 L CNN
F 1 "1000uFX25Vcc" H 9050 2850 50  0000 L CNN
F 2 "" H 8888 2850 30  0000 C CNN
F 3 "" H 8850 3000 60  0000 C CNN
	1    8850 3000
	1    0    0    -1  
$EndComp
Wire Wire Line
	8850 3250 8850 3150
Wire Wire Line
	7800 3250 8850 3250
Connection ~ 8050 3800
Wire Wire Line
	8050 3250 8050 3800
Wire Wire Line
	6850 4000 7800 4000
Wire Wire Line
	7800 4000 7800 3900
Wire Wire Line
	7800 3900 8750 3900
Wire Wire Line
	6900 4100 7850 4100
Wire Wire Line
	7850 4100 7850 4000
Wire Wire Line
	7850 4000 8750 4000
Wire Wire Line
	6850 4200 7900 4200
Wire Wire Line
	7900 4200 7900 4100
Wire Wire Line
	7900 4100 8750 4100
Wire Wire Line
	6850 4300 8000 4300
Wire Wire Line
	8000 4300 8000 4200
Wire Wire Line
	8000 4200 8750 4200
Text GLabel 8250 4300 0    60   Input ~ 12
+5
Wire Wire Line
	8250 4300 8750 4300
Wire Wire Line
	8750 4800 8650 4800
Wire Wire Line
	8650 4800 8650 5050
$Comp
L GND #PWR?
U 1 1 6A8BED49
P 8650 5050
F 0 "#PWR?" H 8650 4800 50  0001 C CNN
F 1 "GND" H 8650 4900 50  0000 C CNN
F 2 "" H 8650 5050 60  0000 C CNN
F 3 "" H 8650 5050 60  0000 C CNN
	1    8650 5050
	1    0    0    -1  
$EndComp
Wire Wire Line
	6850 4900 8550 4900
Text GLabel 7050 4700 2    60   Input ~ 12
GPIO5
Wire Wire Line
	7050 4700 6850 4700
$Comp
L BNC P?
U 1 1 6A8C1BB2
P 9850 2150
F 0 "P?" H 9860 2270 50  0001 C CNN
F 1 "IPEX 1" H 10100 2150 50  0000 C CNN
F 2 "" H 9850 2150 60  0000 C CNN
F 3 "" H 9850 2150 60  0000 C CNN
	1    9850 2150
	1    0    0    -1  
$EndComp
$Comp
L GND #PWR?
U 1 1 6A8C1C62
P 9850 2350
F 0 "#PWR?" H 9850 2100 50  0001 C CNN
F 1 "GND" H 9850 2200 50  0000 C CNN
F 2 "" H 9850 2350 60  0000 C CNN
F 3 "" H 9850 2350 60  0000 C CNN
	1    9850 2350
	1    0    0    -1  
$EndComp
Connection ~ 9700 1900
Wire Wire Line
	7900 5500 7900 6050
Wire Wire Line
	7900 6050 6750 6050
Wire Wire Line
	8050 5800 8050 6200
Wire Wire Line
	8050 6200 6750 6200
Wire Wire Line
	10550 5300 10550 5350
Wire Wire Line
	10650 5300 10550 5300
Connection ~ 10550 5300
Wire Wire Line
	9900 5500 9900 5300
Connection ~ 9900 5300
Wire Wire Line
	9900 5300 9650 5300
Wire Bus Line
	9900 3850 9900 3450
Connection ~ 9900 3450
Connection ~ 9900 2850
Connection ~ 8400 5800
$Comp
L GND #PWR?
U 1 1 6A8E1426
P 8450 6250
F 0 "#PWR?" H 8450 6000 50  0001 C CNN
F 1 "GND" H 8450 6100 50  0000 C CNN
F 2 "" H 8450 6250 60  0000 C CNN
F 3 "" H 8450 6250 60  0000 C CNN
	1    8450 6250
	1    0    0    -1  
$EndComp
Wire Wire Line
	8450 6250 8450 6050
Connection ~ 8450 6050
Text Notes 1150 7200 0    60   ~ 12
3) Modo Master JUMP M/S = 0\n   Modo Slave    JUMP M/S = 1
Text Notes 1150 7050 0    60   ~ 12
4) AD-AUX , Puede usarse para la \nmedicion de temperatura interna \ncon un LM35 o meir corriente de consumo\nde la Luinaria si fuera necesario.\n\n
$Comp
L CONN_01X04 JP6
U 1 1 6A95AA13
P 3150 5600
F 0 "JP6" H 3150 5850 50  0000 C CNN
F 1 "AHT10" V 3250 5600 50  0000 C CNN
F 2 "" H 3150 5600 60  0000 C CNN
F 3 "" H 3150 5600 60  0000 C CNN
	1    3150 5600
	-1   0    0    -1  
$EndComp
Text GLabel 3500 5450 2    60   Input ~ 12
5VCC
Text GLabel 3800 5550 2    60   Input ~ 12
GND
Text GLabel 3500 5650 2    60   Input ~ 12
SCL
Text GLabel 3800 5750 2    60   Input ~ 12
SDA
Wire Wire Line
	3500 5450 3350 5450
Wire Wire Line
	3350 5550 3800 5550
Wire Wire Line
	3500 5650 3350 5650
Wire Wire Line
	3350 5750 3800 5750
Text Notes 3100 5950 0    60   ~ 12
N.C
Wire Wire Line
	6850 5000 7250 5000
Text GLabel 7250 5000 2    60   Input ~ 12
INFOFC
$Comp
L 4N25 IC3
U 1 1 6AA42838
P 5900 7300
F 0 "IC3" H 5700 7500 50  0000 L CNN
F 1 "PC817S" H 5900 7500 50  0000 L CNN
F 2 "DIP-6" H 5700 7100 50  0000 L CIN
F 3 "" H 5900 7300 50  0000 L CNN
	1    5900 7300
	1    0    0    -1  
$EndComp
$Comp
L GND #PWR?
U 1 1 6AA42DAB
P 6350 7550
F 0 "#PWR?" H 6350 7300 50  0001 C CNN
F 1 "GND" H 6350 7400 50  0000 C CNN
F 2 "" H 6350 7550 60  0000 C CNN
F 3 "" H 6350 7550 60  0000 C CNN
	1    6350 7550
	1    0    0    -1  
$EndComp
Wire Wire Line
	6200 7400 6350 7400
Wire Wire Line
	6350 7400 6350 7550
Wire Wire Line
	6200 7300 6450 7300
Text GLabel 6450 7300 2    60   Input ~ 12
INFOFC
$Comp
L R_Small R9
U 1 1 6AA4E35B
P 5400 7200
F 0 "R9" V 5500 7150 50  0000 L CNB
F 1 "470" V 5300 7200 50  0000 L CNN
F 2 "" H 5400 7200 60  0000 C CNN
F 3 "" H 5400 7200 60  0000 C CNN
	1    5400 7200
	0    1    1    0   
$EndComp
Wire Wire Line
	5600 7200 5500 7200
Wire Wire Line
	5050 7400 5600 7400
Wire Wire Line
	5050 7200 5300 7200
Wire Bus Line
	5050 7100 5050 7500
Wire Bus Line
	5050 7500 4600 7500
Wire Bus Line
	4600 7500 4600 7100
Wire Bus Line
	4600 7100 5050 7100
Text Notes 4150 7750 0    60   ~ 12
MODULO HI-LINK\n12 Vcc 3W
Wire Wire Line
	4600 7200 4300 7200
Wire Wire Line
	4600 7400 4300 7400
Text GLabel 4300 7200 0    60   Input ~ 12
L
Text GLabel 4300 7400 0    60   Input ~ 12
N
Text Notes 3750 7050 0    60   ~ 12
TENSION PROVENIENTE \nDEL FOTOCONTROL\n110/220 Vca
Text GLabel 8050 5000 2    60   Input ~ 12
NoUsar
Connection ~ 9900 5100
Wire Wire Line
	9900 5100 8750 5100
Wire Wire Line
	8750 5100 8750 4900
Wire Wire Line
	6900 5100 7750 5100
Wire Wire Line
	7750 5100 7750 5000
Wire Wire Line
	7750 5000 8050 5000
Wire Wire Line
	8550 4900 8550 4600
Wire Wire Line
	8550 4600 8750 4600
Connection ~ 8750 4800
Wire Bus Line
	2350 4700 2350 5250
Wire Bus Line
	2350 5250 2700 5250
Wire Bus Line
	2700 5250 2700 4700
Wire Bus Line
	2700 4700 2350 4700
Wire Wire Line
	1750 4800 2350 4800
Wire Wire Line
	1250 5150 2350 5150
Wire Wire Line
	2700 4800 2800 4800
Wire Wire Line
	2800 4800 2800 4400
Text Notes 2450 5000 0    60   ~ 12
RES
Text Notes 2400 5150 0    60   ~ 12
4
Text Notes 2400 4850 0    60   ~ 12
3
Text Notes 2600 5150 0    60   ~ 12
1
Text Notes 2600 4850 0    60   ~ 12
2
Wire Bus Line
	2700 4350 2450 4350
Wire Wire Line
	2800 4400 2700 4400
Wire Wire Line
	2050 4400 2450 4400
Text Notes 2350 4300 0    60   ~ 12
LUMINARIA
Text GLabel 2050 4400 0    60   Input ~ 12
L
Text GLabel 2050 4200 0    60   Input ~ 12
N
Text Notes 1850 4050 0    60   ~ 12
220 Vca
Connection ~ 10450 3450
Wire Wire Line
	8850 2550 8850 2850
Wire Wire Line
	8450 2850 9900 2850
Text Notes 5800 7650 0    60   ~ 0
SOP4
Text Notes 4750 7350 0    60   ~ 12
FM1
$Comp
L R_Small R12
U 1 1 6AB281E2
P 5100 7650
F 0 "R12" V 5200 7600 50  0000 L CNB
F 1 "470" V 5000 7650 50  0000 L CNN
F 2 "" H 5100 7650 60  0000 C CNN
F 3 "" H 5100 7650 60  0000 C CNN
	1    5100 7650
	0    1    1    0   
$EndComp
$Comp
L LED L2
U 1 1 6AB28A45
P 5400 7650
F 0 "L2" H 5400 7750 50  0000 C CNN
F 1 "ROJO" H 5400 7550 50  0000 C CNN
F 2 "" H 5400 7650 60  0000 C CNN
F 3 "" H 5400 7650 60  0000 C CNN
	1    5400 7650
	-1   0    0    1   
$EndComp
Wire Wire Line
	5600 7400 5600 7650
Wire Wire Line
	5000 7650 5000 7550
Wire Wire Line
	5000 7550 5100 7550
Wire Wire Line
	5100 7550 5100 7200
Connection ~ 5100 7200
Connection ~ 5600 7400
$Comp
L CONN_01X04 JP6
U 1 1 6AB2867F
P 6300 2900
F 0 "JP6" H 6300 3150 50  0000 C CNB
F 1 "ATH10" V 6400 2900 50  0000 C CNN
F 2 "" H 6300 2900 60  0000 C CNN
F 3 "" H 6300 2900 60  0000 C CNN
	1    6300 2900
	-1   0    0    1   
$EndComp
Text GLabel 6700 3050 2    60   Input ~ 12
5VCC
Text GLabel 7050 2950 2    60   Input ~ 12
GND
Text GLabel 6700 2850 2    60   Input ~ 12
SCL
Text GLabel 7050 2750 2    60   Input ~ 12
SDA
Wire Wire Line
	6500 3050 6700 3050
Wire Wire Line
	7050 2950 6500 2950
Wire Wire Line
	6500 2850 6700 2850
Wire Wire Line
	6500 2750 7050 2750
Text Notes 7250 2610 2    60   ~ 12
SENSOR DE TEMP. Y HR
Text Notes 9050 3850 0    60   ~ 0
GND
Text Notes 9050 3950 0    60   ~ 0
SCL
Text Notes 9050 4050 0    60   ~ 0
TX0
Text Notes 9050 4150 0    60   ~ 0
RX0
Text Notes 9050 4250 0    60   ~ 0
SDA
Text Notes 9050 4350 0    60   ~ 0
+5VCC
Text Notes 9050 4850 0    60   ~ 0
GND
Text Notes 9050 4950 0    60   ~ 0
+12VCC
$Comp
L R_Small R13
U 1 1 6AB43562
P 7650 4800
F 0 "R13" V 7550 4850 50  0000 L CNB
F 1 "68" V 7550 4700 50  0000 L CNB
F 2 "" H 7650 4800 60  0000 C CNN
F 3 "" H 7650 4800 60  0000 C CNN
	1    7650 4800
	0    1    1    0   
$EndComp
Text GLabel 7800 4800 2    60   Input ~ 12
SALIDA-4
Connection ~ 8750 4500
Wire Notes Line
	9300 3750 9350 3750
Wire Notes Line
	9350 3750 9350 4250
Wire Notes Line
	9350 4250 9300 4250
Text Notes 9500 4200 1    60   ~ 0
USADOS
$Comp
L TEMPLATE J?
U 1 1 6ABA6328
P 4500 1300
F 0 "J?" V 4700 1600 50  0001 L BNN
F 1 "PAD 14" V 4700 1300 50  0001 L BNN
F 2 "" H 4500 1300 60  0000 C CNN
F 3 "" H 4500 1300 60  0000 C CNN
	1    4500 1300
	0    -1   -1   0   
$EndComp
$Comp
L TEMPLATE J?
U 1 1 6ABA6770
P 4500 1500
F 0 "J?" V 4700 1800 50  0001 L BNN
F 1 "PAD 14" V 4700 1500 50  0001 L BNN
F 2 "" H 4500 1500 60  0000 C CNN
F 3 "" H 4500 1500 60  0000 C CNN
	1    4500 1500
	0    -1   -1   0   
$EndComp
$Comp
L TEMPLATE J?
U 1 1 6ABA6831
P 4500 1700
F 0 "J?" V 4700 2000 50  0001 L BNN
F 1 "PAD 14" V 4700 1700 50  0001 L BNN
F 2 "" H 4500 1700 60  0000 C CNN
F 3 "" H 4500 1700 60  0000 C CNN
	1    4500 1700
	0    -1   -1   0   
$EndComp
Wire Wire Line
	4500 1200 4500 1300
Wire Wire Line
	4500 1600 4500 1700
Wire Wire Line
	4500 1400 4500 1550
Text GLabel 5050 1500 2    60   Input ~ 12
SALIDA-4
Text GLabel 4050 1450 0    60   Input ~ 12
salida4
Wire Bus Line
	2450 4350 2450 4450
Wire Bus Line
	2450 4450 2700 4450
Wire Bus Line
	2700 4450 2700 4350
Text Notes 2200 4550 0    60   ~ 12
220Vac/6A
Text GLabel 2800 2200 1    60   Input ~ 12
ANT.LTE
Wire Wire Line
	2600 2200 2600 2550
Wire Wire Line
	2800 2200 2800 2550
Text Notes 3650 1300 0    60   ~ 12
OPCIONAL
Connection ~ 4750 1300
Text GLabel 7800 3250 0    60   Input ~ 12
GND
Connection ~ 8050 3250
Wire Wire Line
	4500 1700 5000 1700
Wire Wire Line
	4500 2350 5250 2350
Connection ~ 5000 2350
Wire Wire Line
	4500 1500 5050 1500
Wire Wire Line
	4750 1300 4750 3300
Connection ~ 5650 3000
Wire Wire Line
	8850 2650 8750 2650
Wire Wire Line
	9900 2850 9900 3450
Wire Wire Line
	1650 3600 1250 3600
Text GLabel 5250 2350 2    60   Input ~ 12
GND
Wire Wire Line
	10400 3200 10400 3300
Wire Wire Line
	10400 3300 10550 3300
Connection ~ 10450 3300
Wire Wire Line
	2050 4200 2900 4200
Wire Wire Line
	2900 4200 2900 5150
Wire Wire Line
	2900 5150 2700 5150
Connection ~ 2700 5150
Connection ~ 2350 5150
Connection ~ 2350 4800
Connection ~ 2700 4800
Text GLabel 3900 4600 0    60   Input ~ 12
salida3
Wire Wire Line
	4050 4600 3900 4600
Wire Wire Line
	4500 3550 4200 3550
Wire Wire Line
	4200 3550 4200 3450
Wire Wire Line
	4200 3450 4050 3450
Connection ~ 4500 3500
Text GLabel 3900 4350 0    60   Input ~ 12
salida2
Wire Wire Line
	4050 4350 3900 4350
Wire Wire Line
	4200 2850 4200 2750
Wire Wire Line
	4200 2750 4050 2750
Connection ~ 4500 2800
Wire Wire Line
	4200 2850 4500 2850
Text GLabel 3900 4100 0    60   Input ~ 12
salida1
Wire Wire Line
	4050 4100 3900 4100
Wire Wire Line
	4500 2200 4200 2200
Wire Wire Line
	4200 2200 4200 2100
Wire Wire Line
	4200 2100 4050 2100
Connection ~ 4500 2150
Wire Wire Line
	1900 2150 1650 2150
Wire Wire Line
	1200 1450 1200 1350
Wire Wire Line
	1200 750  1200 600 
Wire Wire Line
	1750 4350 1750 4800
Connection ~ 1250 5150
$Comp
L CP1_Small C11
U 1 1 6AD792BB
P 4700 6400
F 0 "C11" H 4550 6550 50  0000 L CNN
F 1 "22X6.3" H 4350 6400 50  0000 L CNN
F 2 "" H 4700 6400 60  0000 C CNN
F 3 "" H 4700 6400 60  0000 C CNN
	1    4700 6400
	1    0    0    -1  
$EndComp
$Comp
L C_Small C9
U 1 1 6AD79E45
P 4900 6400
F 0 "C9" H 4950 6550 50  0000 L CNN
F 1 "0.1" H 5050 6400 50  0000 L CNN
F 2 "" H 4900 6400 60  0000 C CNN
F 3 "" H 4900 6400 60  0000 C CNN
	1    4900 6400
	1    0    0    -1  
$EndComp
Connection ~ 4900 6300
Wire Wire Line
	4850 6150 4850 6050
Wire Wire Line
	4850 6050 4750 6050
Wire Wire Line
	8400 5800 8050 5800
Text Notes 2300 1150 0    60   ~ 0
1
Text Notes 2100 950  0    60   ~ 0
4
Text Notes 2100 1300 0    60   ~ 0
2
Wire Wire Line
	4050 1450 4200 1450
Wire Wire Line
	4200 1450 4200 1550
Wire Wire Line
	4200 1550 4500 1550
Connection ~ 4500 1500
Connection ~ 1900 2150
Connection ~ 2600 2550
Connection ~ 2800 2550
Connection ~ 5100 5600
Wire Wire Line
	7950 1650 8850 1650
Text GLabel 7950 1650 0    60   Input ~ 12
DIO05
Wire Wire Line
	10400 1650 10400 1700
Wire Wire Line
	10400 1350 10150 1350
Wire Wire Line
	10150 900  10150 1500
Wire Wire Line
	10150 1500 9750 1500
Wire Wire Line
	9750 1500 9750 1350
Wire Wire Line
	9650 1350 9800 1350
Connection ~ 9750 1350
Wire Wire Line
	9750 850  9750 1250
Text GLabel 9750 850  2    60   Input ~ 12
DIO00
Wire Wire Line
	4300 4800 4300 4600
Wire Wire Line
	4300 4600 4250 4600
Wire Wire Line
	4400 4700 4400 4350
Wire Wire Line
	4400 4350 4250 4350
Wire Wire Line
	4500 4600 4500 4100
Wire Wire Line
	4500 4100 4250 4100
$Comp
L R_Small R8
U 1 1 6AEBFA7D
P 7750 2350
F 0 "R8" H 7500 2350 50  0000 L CNB
F 1 "270" H 7500 2250 50  0000 L CNB
F 2 "" H 7750 2350 60  0000 C CNN
F 3 "" H 7750 2350 60  0000 C CNN
	1    7750 2350
	1    0    0    -1  
$EndComp
$Comp
L Led_Small L4
U 1 1 6AEBFB2A
P 7750 2650
F 0 "L4" V 7750 2500 50  0000 L CNB
F 1 "Led Rojo" V 7850 2250 50  0000 L CNB
F 2 "" V 7750 2650 60  0000 C CNN
F 3 "" V 7750 2650 60  0000 C CNN
	1    7750 2650
	0    -1   -1   0   
$EndComp
$Comp
L GND #PWR?
U 1 1 6AEBFBB5
P 7750 2850
F 0 "#PWR?" H 7750 2600 50  0001 C CNN
F 1 "GND" H 7750 2700 50  0000 C CNN
F 2 "" H 7750 2850 60  0000 C CNN
F 3 "" H 7750 2850 60  0000 C CNN
	1    7750 2850
	1    0    0    -1  
$EndComp
Text GLabel 7550 2200 0    60   Input ~ 12
DIO05
Wire Wire Line
	7750 2850 7750 2750
Wire Wire Line
	7750 2550 7750 2450
Wire Wire Line
	7750 2250 7750 2200
Wire Wire Line
	7750 2200 7550 2200
Text Notes 600  2900 0    60   ~ 12
30
Text Notes 600  3100 0    60   ~ 12
31
Text Notes 550  2750 0    60   ~ 12
ESP32
$Comp
L CP1_Small C12
U 1 1 6AECB7B1
P 10400 1000
F 0 "C12" H 10250 1150 50  0000 L CNN
F 1 "22X16" V 10250 800 50  0000 L CNN
F 2 "" H 10400 1000 60  0000 C CNN
F 3 "" H 10400 1000 60  0000 C CNN
	1    10400 1000
	1    0    0    -1  
$EndComp
$Comp
L GND #PWR?
U 1 1 6AECCF15
P 10400 1150
F 0 "#PWR?" H 10400 900 50  0001 C CNN
F 1 "GND" H 10400 1000 50  0000 C CNN
F 2 "" H 10400 1150 60  0000 C CNN
F 3 "" H 10400 1150 60  0000 C CNN
	1    10400 1150
	1    0    0    -1  
$EndComp
Wire Wire Line
	10400 1100 10400 1150
Wire Wire Line
	10400 900  10150 900 
Connection ~ 10150 1350
$Comp
L R_Small R11
U 1 1 6AEDCFF1
P 7450 5600
F 0 "R11" H 7500 5650 50  0000 L CNB
F 1 "4K7" H 7500 5550 50  0000 L CNN
F 2 "" H 7450 5600 60  0000 C CNN
F 3 "" H 7450 5600 60  0000 C CNN
	1    7450 5600
	1    0    0    -1  
$EndComp
Text GLabel 7350 5800 0    60   Input ~ 0
3V3
Wire Wire Line
	7450 5700 7450 5800
Wire Wire Line
	7450 5800 7350 5800
Wire Wire Line
	7450 5500 7450 5450
Wire Wire Line
	7450 5450 7700 5450
Wire Wire Line
	7700 5450 7700 5200
Connection ~ 7700 5200
Text Notes 7250 5650 0    60   ~ 12
N.C
$Comp
L AP1117D33 U?
U 1 1 6AF76FA6
P 7300 1250
F 0 "U?" H 7400 1000 50  0000 C CNN
F 1 "AP1117D33" H 7300 1500 50  0000 C CNN
F 2 "" H 7300 1250 60  0000 C CNN
F 3 "" H 7300 1250 60  0000 C CNN
	1    7300 1250
	1    0    0    -1  
$EndComp
Text Notes 7150 950  0    60   ~ 12
SOT223
$Comp
L GND #PWR?
U 1 1 6AF77A85
P 7300 1550
F 0 "#PWR?" H 7300 1300 50  0001 C CNN
F 1 "GND" H 7300 1400 50  0000 C CNN
F 2 "" H 7300 1550 60  0000 C CNN
F 3 "" H 7300 1550 60  0000 C CNN
	1    7300 1550
	1    0    0    -1  
$EndComp
Text GLabel 6950 1250 0    60   Input ~ 12
5Vcc
Wire Wire Line
	7000 1250 6950 1250
Text GLabel 7700 1250 2    60   Input ~ 12
3V3
Wire Wire Line
	7700 1250 7600 1250
$Comp
L C C13
U 1 1 6AF79208
P 7000 1550
F 0 "C13" H 6800 1650 50  0000 L CNB
F 1 "0,1" H 6850 1450 50  0000 L CNN
F 2 "" H 7038 1400 30  0000 C CNN
F 3 "" H 7000 1550 60  0000 C CNN
	1    7000 1550
	1    0    0    -1  
$EndComp
$Comp
L GND #PWR?
U 1 1 6AF792D4
P 7000 1700
F 0 "#PWR?" H 7000 1450 50  0001 C CNN
F 1 "GND" H 7000 1550 50  0000 C CNN
F 2 "" H 7000 1700 60  0000 C CNN
F 3 "" H 7000 1700 60  0000 C CNN
	1    7000 1700
	1    0    0    -1  
$EndComp
Wire Wire Line
	7000 1400 7000 1250
Connection ~ 7000 1250
Connection ~ 3650 1000
Wire Wire Line
	7800 4800 7750 4800
Wire Wire Line
	7550 4800 6850 4800
Wire Wire Line
	5950 4100 5000 4100
Wire Wire Line
	5000 4100 5000 4150
Wire Wire Line
	5000 4150 4900 4150
Text Notes 9050 4650 0    60   ~ 12
GPIO16-TX
Text Notes 9050 4550 0    60   ~ 0
+5VCC
$Comp
L CONN_01X06 P?
U 1 1 6AF78C09
P 8950 4050
F 0 "P?" H 8950 4400 50  0001 C CNN
F 1 "CONN_01X06" V 9050 4050 50  0001 C CNN
F 2 "" H 8950 4050 60  0000 C CNN
F 3 "" H 8950 4050 60  0000 C CNN
	1    8950 4050
	1    0    0    -1  
$EndComp
$Comp
L CONN_01X05 P?
U 1 1 6AF78C98
P 8950 4700
F 0 "P?" H 8950 5000 50  0001 C CNN
F 1 "CONN_01X05" V 9050 4700 50  0001 C CNN
F 2 "" H 8950 4700 60  0000 C CNN
F 3 "" H 8950 4700 60  0000 C CNN
	1    8950 4700
	1    0    0    -1  
$EndComp
Wire Wire Line
	8750 4500 8550 4500
Wire Wire Line
	8550 4500 8550 4300
Connection ~ 8550 4300
NoConn ~ 8750 4700
Text Notes 9050 4750 0    60   ~ 12
GPIO34-RX
Wire Bus Line
	10300 2050 10900 2050
Wire Bus Line
	10900 2050 10900 2800
Wire Bus Line
	10900 2800 10300 2800
Wire Bus Line
	10300 2800 10300 2050
$Comp
L CONN_01X04 M5
U 1 1 6AF7A277
P 10600 2750
F 0 "M5" V 10600 2350 50  0000 C CNB
F 1 "NE06-0-001" V 10700 2750 50  0000 C CNN
F 2 "" H 10600 2750 60  0000 C CNN
F 3 "" H 10600 2750 60  0000 C CNN
	1    10600 2750
	0    -1   -1   0   
$EndComp
Text GLabel 10850 2950 2    60   Input ~ 12
5Vcc
Wire Wire Line
	10850 2950 10750 2950
Text GLabel 10750 3100 2    60   Input ~ 12
RX-NEO
Wire Wire Line
	10650 2950 10650 3100
Wire Wire Line
	10650 3100 10750 3100
Text GLabel 10450 3100 0    60   Input ~ 12
TX-NEO
Wire Wire Line
	10550 2950 10550 3100
Wire Wire Line
	10550 3100 10450 3100
Wire Wire Line
	9950 2950 10450 2950
Wire Wire Line
	9950 2950 9950 3450
Wire Wire Line
	10450 3300 10450 3450
Wire Bus Line
	10450 2250 10450 2550
Wire Bus Line
	10450 2550 10750 2550
Wire Bus Line
	10750 2550 10750 2250
Wire Bus Line
	10750 2250 10450 2250
Text Notes 9200 2700 0    60   ~ 12
GPIO16-TX a RX-NEO
Text Notes 9200 2800 0    60   ~ 12
GPIO34-RX a TX-NEO
NoConn ~ 10800 2150
Text GLabel 10800 1900 1    60   Input ~ 12
ANTENA-GPS-NEO
Wire Wire Line
	10800 2150 10800 1900
$EndSCHEMATC
