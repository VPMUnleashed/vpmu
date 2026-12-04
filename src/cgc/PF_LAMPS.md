# Pulp Fiction's lamps

PinMAME's lamp numbers follow the game program's outputs, not the manual's lamp IDs: L00 is PinMAME
lamp 27. This note links the two, so a table can wire its inserts, GI and flashers in `UpdateLamp`.

The manual's IDs are L for the playfield's lights, F for its flashers, CL for the coin door, BL for
the backbox and TL for the topper (LE only). GI1-GI45 have no outputs of their own: L97 and L98 drive
those strings. The IDs jump in places: L56, L72, L93 and F12 do not exist.

## The rules

- Lamps 1-225 are the program's outputs 0-224: lamp = output + 1. That number is not the manual's: use
  the tables below.
- Lamps 226-253 are the score displays' commas: display d's digit p (0-6 from the left) is lamp
  226 + 7 (d - 1) + p.
- An RGB light is three lamps, and their order differs: L33-L43 run blue, red, green; L97-L99 run
  green, red, blue. Use the table.
- F13-F18 are coils, wired to lamp outputs: use solenoids 51-57, not the lamps.

## Fades

A table needs physical outputs on. Either set `UseVPMModSol = 2` before `core.vbs` loads, or set
`Controller.SolMask(2) = 2` before `Run`, as `Pulp Fiction 0.001-PinMAME.vpx` does.
`Controller.ChangedLamps` then gives each lamp's level, 0-255; `core.vbs` scales it to 0-1 for its
`Lights()` array, and a table reading `ChangedLamps` itself divides by 255. Without this every lamp
arrives as 0 or 1, and all of the fading below is lost.

The game fades its lamps in two ways, and PinMAME reports both as levels:

| Lamps | What the game does | What PinMAME reports |
|---|---|---|
| 1-120, 169-192, 224-225 (Kind: on-time) | Switches each lamp, most of them about 1,070 times a second | The lamp's on-time over its last 32 packets, about 30 ms |
| 121-168, 193-223 (Kind: level) | Sends a level, 0-255 | That level |

The program builds an on-time lamp's output each loop (0x57a8c) from two patterns:

- **A ramp**, each time the lamp turns on or off. This is the Lamp Ramping adjustment: OFF, FAST (20
  steps), NORMAL (56, the default) or SLOW (112), at about a millisecond a step.
- **A duty**, 0-100%, which lamp shows set. In attract, L07 Shoot Again was held at 90%, then at 50%.
  L53, L57 and L73 are RGB lights on on-time outputs, so duty is what colours them: one snapshot of
  L53 had red at 78%, green at 39% and blue off.

A held duty wobbles by one step of the 32, a level of about 8. That is expected. These levels already
carry the game's ramps, so a VPX light's own fader would fade them a second time.

The GI fades as levels too. L97-L99 are the playfield's RGB GI, and BL17 and BL18 are on-time lamps.
The PWM settings (image bytes 16-17) are not a fade path: only start-up, the adjustments and the
PWM test change them, no game code does.

PinMAME does not show one thing. The Lamp Brightness adjustment (01.16) is PWM setting 3, PF LAMP, a
master dimmer on the lamps' supply, so lowering it dims the real machine but not these levels. Its
default is 255, so a table only sees this if the setting is changed.

## How this was checked

- **The program's own table.** The lamp test reads 197 records of 24 bytes at 0xa185c (found the way
  the coil table at 0xa1668 was): two message words, the output, the manual number, a type and a bank
  (1 L, 2 BL, 3 CL, 4 TL, 5 F). Its 151 IDs match the manual's exactly, in both directions.
- **The lamp test, every entry.** The Single Lamp test ran on the final build through all 197 entries.
  Each step's display (name, location, number) matched its record, and the lamp that blinked was
  output + 1: no mismatches. To repeat it, run `cgc_lptest` with `--alpha --lamps` and
  press Enter (79), Volume Up (78) eight times, then Enter three times for SYSTEM TESTS, LAMP TESTS and
  SINGLE LAMP. Each Volume Up then steps one entry.
- **The colours.** The Color Test lit each channel alone and confirmed red, green and blue on all 24
  RGB lights.
- **The commas.** They light the same scores as before the renumbering, one lamp number higher. With
  2,400,000 on display 4, lamps 247 and 250 are on: digits 0 and 3 from the left.
- **The fades.** Over the same 21 seconds of attract, the previous build reported on-time lamps only
  as 0 or 255; this one reports about 80% of their changes at levels between. All Lamps now ramps
  lamp 1 up as 55, 119, 239, 255 and down as 151, 31, 0. L53's red fades from 239 to 0 over 300 ms, where
  the previous build showed one step. Duties and ramps were read from the program's lamp records.

## Not confirmed

- Rows marked `unconfirmed` have no entry in the program's table and no manual ID. Most light only in
  All Lamps, All 8-Bit or the PWM test, so they are probably unused. Lamps 208 and 217-219 are
  different: the attract and game drive them, and 217-219 are an RGB light, but nothing names them.
- F13 and F14, the gates, did not fire in these runs. Their numbers come from the program's coil table
  (0x80118) and the coil test recorded in pf-boot's README. F15-F18 fired at power-up.
- Fades were seen in attract, the lamp tests and the start of a game, not through a whole game, and
  not in VPX itself.
- PinMAME does not see four motor bits the program sends beside lamps 224 and 225 (bits 1, 2, 4 and 5
  of PWM page 0's last byte). Read from the code only, they are probably the topper's dancers.

## By manual ID

| Manual ID | Function | PinMAME lamp(s) |
|---|---|---|
| L00 | Ball Save outlane, left | 27 |
| L01 | 3 (left inlane) | 28 |
| L02 | Briefcase Boogie played | 1 |
| L03 | Pawn Shop Panic played | 2 |
| L04 | Roll Scene played | 3 |
| L05 | Cast Chaos played | 4 |
| L06 | Pulp Fiction Frenzy played | 5 |
| L07 | Shoot Again | 6 |
| L08 | 1K (gun bonus) | 7 |
| L09 | 2K (gun bonus) | 8 |
| L10 | 3K (gun bonus) | 9 |
| L11 | 4K (gun bonus) | 10 |
| L12 | 10K (gun bonus) | 11 |
| L13 | 20K (gun bonus) | 12 |
| L14 | 30K (gun bonus) | 13 |
| L15 | 40K (gun bonus) | 14 |
| L16 | 50K (gun bonus) | 15 |
| L17 | 1X (gun bonus multiplier) | 16 |
| L18 | 2X (gun bonus multiplier) | 17 |
| L19 | 3X (gun bonus multiplier) | 18 |
| L20 | 4X (gun bonus multiplier) | 19 |
| L21 | 4 (right inlane) | 29 |
| L22 | Ball Save outlane, right | 30 |
| L23 | Advance Big Kahuna Bonus arrow | 20 |
| L24 | Collect Gun Bonus arrow | 21 |
| L25 | Jules character | 49 |
| L26 | Mia character | 50 |
| L27 | Jimmie character | 51 |
| L28 | Vincent character | 52 |
| L29 | Mr. Wolf character | 53 |
| L30 | Royale With Cheese | 22 |
| L31 | Left 2-target bank, bottom arrow | 23 |
| L32 | Left 2-target bank, top arrow | 24 |
| L33 | PULP FICTION letter 1 (P) | R 122, G 123, B 121 |
| L34 | PULP FICTION letter 2 (U) | R 125, G 126, B 124 |
| L35 | PULP FICTION letter 3 (L) | R 128, G 129, B 127 |
| L36 | PULP FICTION letter 4 (P) | R 131, G 132, B 130 |
| L37 | PULP FICTION letter 5 (F) | R 134, G 135, B 133 |
| L38 | PULP FICTION letter 6 (I) | R 137, G 138, B 136 |
| L39 | PULP FICTION letter 7 (C) | R 140, G 141, B 139 |
| L40 | PULP FICTION letter 8 (T) | R 143, G 144, B 142 |
| L41 | PULP FICTION letter 9 (I) | R 146, G 147, B 145 |
| L42 | PULP FICTION letter 10 (O) | R 149, G 150, B 148 |
| L43 | PULP FICTION letter 11 (N) | R 152, G 153, B 151 |
| L44 | Right 2-target bank, bottom arrow | 25 |
| L45 | Right 2-target bank, top arrow | 26 |
| L46 | 3-bank drop target, left arrow | 41 |
| L47 | 3-bank drop target, center arrow | 42 |
| L48 | 3-bank drop target, right arrow | 43 |
| L49 | Lock arrow (under Pawn Shop) | 31 |
| L50 | Lock 1 (Pawn Shop sign), green | 36 |
| L51 | Lock 2 (Pawn Shop sign), green | 35 |
| L52 | Lock 3 (Pawn Shop sign), green | 34 |
| L53 | Payoff arrow (Pawn Shop sign) | R 37, G 39, B 38 |
| L54 | Drive Fast MPH Bonus (Pawn Shop sign) | 40 |
| L55 | Super Spinner (left orbit) | 61 |
| L57 | Payoff arrow (left orbit) | R 65, G 67, B 66 |
| L58 | Payoff arrow (inline DTs) | R 158, G 159, B 157 |
| L59 | Briefcase Boogie Lock arrow (inline DTs) | 62 |
| L60 | 6 (inline DT, bottom) | 57 |
| L61 | 6 (inline DT, center) | 58 |
| L62 | 6 (inline DT, top) | 59 |
| L63 | Payoff arrow (Roll Scene lane) | R 155, G 156, B 154 |
| L64 | Collect Character arrow (Roll Scene lane) | 109 |
| L65 | Roll Scene (Roll Scene lane) | 110 |
| L66 | Twist Contest scene (Roll Scene lane) | 111 |
| L67 | BMF Wallet scene (Roll Scene lane) | 112 |
| L68 | Gold Watch scene (Roll Scene lane) | 113 |
| L69 | Clean The Car scene (Roll Scene lane) | 114 |
| L70 | The Shot scene (Roll Scene lane) | 89 |
| L71 | Super Spinner (right orbit) | 115 |
| L73 | Payoff arrow (right orbit) | R 117, G 119, B 118 |
| L74 | Extra Ball arrow | 87 |
| L75 | Big Kahuna Bonus, right | 88 |
| L76 | Hold Cast arrow | 32 |
| L77 | Big Kahuna Bonus, left | 33 |
| L78 | Right jet bumper | 84 |
| L79 | Center jet bumper | 85 |
| L80 | Left jet bumper | 86 |
| L81 | Starts Character saucer arrow 1 (left, red) | 100 |
| L82 | Starts Character saucer arrow 2 (red) | 101 |
| L83 | Starts Character saucer arrow 3 (center, blue) | 102 |
| L84 | Starts Character saucer arrow 4 (red) | 103 |
| L85 | Starts Character saucer arrow 5 (right, red) | 104 |
| L86 | 1 (top left lane) | 106 |
| L87 | 2 (top right lane) | 107 |
| L88 | Lock 1 (briefcase sign), green | 95 |
| L89 | Lock 2 (briefcase sign), green | 94 |
| L90 | Lock 3 (briefcase sign), green | 93 |
| L91 | Jules sculpture spotlight | 60 |
| L92 | Vince sculpture spotlight | 96 |
| L94 | 1X (Big Kahuna Bonus sign), red | 99 |
| L95 | 2X (Big Kahuna Bonus sign), red | 98 |
| L96 | 3X (Big Kahuna Bonus sign), red | 97 |
| L97 | Playfield GI, right side | R 161, G 160, B 162 |
| L98 | Playfield GI, left side | R 164, G 163, B 165 |
| L99 | GI strips: cabinet light box, Pawn Shop sign, bottom arch | R 167, G 166, B 168 |
| F00 | Divine Intervention flasher | 44 |
| F01 | Heads Up arrow flasher | 45 |
| F02 | Royale w/Cheese sculpture flasher | 46 |
| F03 | Bullseye Magnet flasher | 47 |
| F04 | Mia dancing silhouette flasher | 48 |
| F05 | Vince dancing silhouette flasher | 120 |
| F06 | Briefcase interior flasher 1 | 81 |
| F07 | Briefcase interior flasher 2 | 82 |
| F08 | Briefcase interior flasher 3 | 83 |
| F09 | Gold watch toy flasher | 54 |
| F10 | When Flashing Big Kahuna Bonus sign flasher | 105 |
| F11 | Briefcase lock exit flasher | 108 |
| F13 | Coil 52, right gate | 91 (coil, use the solenoid) |
| F14 | Coil 51, left gate | 92 (coil, use the solenoid) |
| F15 | Coil 54, inline bottom drop retract | 74 (coil, use the solenoid) |
| F16 | Coil 55, inline center drop retract | 75 (coil, use the solenoid) |
| F17 | Coil 56, inline top drop retract | 76 (coil, use the solenoid) |
| F18 | Coil 57, Roll Scene drop retract | 90 (coil, use the solenoid) |
| F19 | Drive Fast red car flasher (left orbit) | 73 |
| F20 | Drive Fast lavender car flasher (right orbit) | 116 |
| CL00 | Coin door art GI | 169 |
| CL01 | Start button light | 170 |
| BL00 | Jimmie backglass flasher | 172 |
| BL01 | Mia backglass flasher | 173 |
| BL02 | Jules backglass flasher | 174 |
| BL03 | Vince backglass flasher | 175 |
| BL04 | Mr. Wolf backglass flasher | 176 |
| BL05 | Jules sculpture overhead flasher | 177 |
| BL06 | Match backglass light | 178 |
| BL07 | Marsellus backglass flasher | 179 |
| BL08 | Butch backglass flasher | 180 |
| BL09 | Vince sculpture overhead flasher | 181 |
| BL10 | Game Over backglass light | 182 |
| BL11 | Tilt! backglass light | 183 |
| BL12 | Player 1 Up backglass flasher | 189 |
| BL13 | Player 2 Up backglass flasher | 190 |
| BL14 | Player 3 Up backglass flasher | 191 |
| BL15 | Player 4 Up backglass flasher | 192 |
| BL16 | Timer backglass flasher | 185 |
| BL17 | Upper backglass GI string | 186 |
| BL18 | Lower backglass GI string | 187 |
| TL00 | Mia accent light (left) | R 193, G 194, B 195 |
| TL01 | Vince accent light (right) | R 196, G 197, B 198 |
| TL02 | Sign stars, right, ch 1 | 199 |
| TL03 | Sign stars, right, ch 2 | 200 |
| TL04 | Sign stars, right, ch 3 | 201 |
| TL05 | Sign stars, left, ch 1 | 202 |
| TL06 | Sign stars, left, ch 2 | 203 |
| TL07 | Sign stars, left, ch 3 | 204 |
| TL08 | Car headlights, right | 206 |
| TL09 | Car headlights, left | 207 |
| TL10 | Slim's sign | 209 |
| TL11 | Rabbit sign | 211 |
| TL12 | Jack sign | 212 |
| TL13 | Rabbit character (center) | 213 |
| TL14 | Neon sign border strip | R 214, G 215, B 216 |
| TL15 | Stage edge light strip | R 220, G 221, B 222 |
| TL16 | Background light strip | 223 |
| TL17 | Vince flasher (right) | 224 |
| TL18 | Mia flasher (left) | 225 |

## By PinMAME number

| PinMAME | Program output | Manual ID | Function | Kind | Lamp test name |
|---|---|---|---|---|---|
| 1 | 0 | L02 | Briefcase Boogie played | on-time | B-CASE BOOGIE |
| 2 | 1 | L03 | Pawn Shop Panic played | on-time | P SHOP PANIC |
| 3 | 2 | L04 | Roll Scene played | on-time | ROLL SC COMPLET |
| 4 | 3 | L05 | Cast Chaos played | on-time | CAST CHAOS |
| 5 | 4 | L06 | Pulp Fiction Frenzy played | on-time | FRENZY COMPLET |
| 6 | 5 | L07 | Shoot Again | on-time | SHOOT AGAIN |
| 7 | 6 | L08 | 1K (gun bonus) | on-time | BONUS 1K |
| 8 | 7 | L09 | 2K (gun bonus) | on-time | BONUS 2K |
| 9 | 8 | L10 | 3K (gun bonus) | on-time | BONUS 3K |
| 10 | 9 | L11 | 4K (gun bonus) | on-time | BONUS 4K |
| 11 | 10 | L12 | 10K (gun bonus) | on-time | BONUS 10K |
| 12 | 11 | L13 | 20K (gun bonus) | on-time | BONUS 20K |
| 13 | 12 | L14 | 30K (gun bonus) | on-time | BONUS 30K |
| 14 | 13 | L15 | 40K (gun bonus) | on-time | BONUS 40K |
| 15 | 14 | L16 | 50K (gun bonus) | on-time | BONUS 50K |
| 16 | 15 | L17 | 1X (gun bonus multiplier) | on-time | BONUS 1X |
| 17 | 16 | L18 | 2X (gun bonus multiplier) | on-time | BONUS 2X |
| 18 | 17 | L19 | 3X (gun bonus multiplier) | on-time | BONUS 3X |
| 19 | 18 | L20 | 4X (gun bonus multiplier) | on-time | BONUS 4X |
| 20 | 19 | L23 | Advance Big Kahuna Bonus arrow | on-time | ADVANCE KAHUNA |
| 21 | 20 | L24 | Collect Gun Bonus arrow | on-time | COLLECT G BONUS |
| 22 | 21 | L30 | Royale With Cheese | on-time | ROYALE WCHEESE |
| 23 | 22 | L31 | Left 2-target bank, bottom arrow | on-time | L 2BANK BOTTOM |
| 24 | 23 | L32 | Left 2-target bank, top arrow | on-time | L 2BANK TOP |
| 25 | 24 | L44 | Right 2-target bank, bottom arrow | on-time | R 2BANK BOTTOM |
| 26 | 25 | L45 | Right 2-target bank, top arrow | on-time | R 2BANK TOP |
| 27 | 26 | L00 | Ball Save outlane, left | on-time | LEFT B SAVE |
| 28 | 27 | L01 | 3 (left inlane) | on-time | INLANE 3 |
| 29 | 28 | L21 | 4 (right inlane) | on-time | INLANE 4 |
| 30 | 29 | L22 | Ball Save outlane, right | on-time | RIGHT B SAVE |
| 31 | 30 | L49 | Lock arrow (under Pawn Shop) | on-time | P SHOP LOCK |
| 32 | 31 | L76 | Hold Cast arrow | on-time | HOLD CAST |
| 33 | 32 | L77 | Big Kahuna Bonus, left | on-time | KAHUNA LEFT |
| 34 | 33 | L52 | Lock 3 (Pawn Shop sign), green | on-time | P SHOP LOCK 3 |
| 35 | 34 | L51 | Lock 2 (Pawn Shop sign), green | on-time | P SHOP LOCK 2 |
| 36 | 35 | L50 | Lock 1 (Pawn Shop sign), green | on-time | P SHOP LOCK 1 |
| 37 | 36 | L53 | Payoff arrow (Pawn Shop sign) | red, on-time | PAYOFF3 RED |
| 38 | 37 | L53 | Payoff arrow (Pawn Shop sign) | blue, on-time | PAYOFF3 BLUE |
| 39 | 38 | L53 | Payoff arrow (Pawn Shop sign) | green, on-time | PAYOFF3 GREEN |
| 40 | 39 | L54 | Drive Fast MPH Bonus (Pawn Shop sign) | on-time | MPH BONUS |
| 41 | 40 | L46 | 3-bank drop target, left arrow | on-time | C DROP LEFT |
| 42 | 41 | L47 | 3-bank drop target, center arrow | on-time | C DROP CENTER |
| 43 | 42 | L48 | 3-bank drop target, right arrow | on-time | C DROP RIGHT |
| 44 | 43 | F00 | Divine Intervention flasher | on-time | DIVINE INTER |
| 45 | 44 | F01 | Heads Up arrow flasher | on-time | HEADS UP |
| 46 | 45 | F02 | Royale w/Cheese sculpture flasher | on-time | BURGER FLASHER |
| 47 | 46 | F03 | Bullseye Magnet flasher | on-time | MAGNET FLASHER |
| 48 | 47 | F04 | Mia dancing silhouette flasher | on-time | DANCE LEFT |
| 49 | 48 | L25 | Jules character | on-time | JULES |
| 50 | 49 | L26 | Mia character | on-time | MIA |
| 51 | 50 | L27 | Jimmie character | on-time | JIMMIE |
| 52 | 51 | L28 | Vincent character | on-time | VINCENT |
| 53 | 52 | L29 | Mr. Wolf character | on-time | MR WOLF |
| 54 | 53 | F09 | Gold watch toy flasher | on-time | GOLD WATCH |
| 55 | 54 | - | no name or manual ID; lit only by All Lamps and the PWM test | unconfirmed | - |
| 56 | 55 | - | no name or manual ID; lit only by All Lamps and the PWM test | unconfirmed | - |
| 57 | 56 | L60 | 6 (inline DT, bottom) | on-time | L DROP BOTTOM |
| 58 | 57 | L61 | 6 (inline DT, center) | on-time | L DROP CENTER |
| 59 | 58 | L62 | 6 (inline DT, top) | on-time | L DROP TOP |
| 60 | 59 | L91 | Jules sculpture spotlight | on-time | JULES SPOT |
| 61 | 60 | L55 | Super Spinner (left orbit) | on-time | LEFT SPINNER |
| 62 | 61 | L59 | Briefcase Boogie Lock arrow (inline DTs) | on-time | B-CASE LOCK |
| 63 | 62 | - | no name or manual ID; lit only by All Lamps and the PWM test | unconfirmed | - |
| 64 | 63 | - | no name or manual ID; lit only by All Lamps and the PWM test | unconfirmed | - |
| 65 | 64 | L57 | Payoff arrow (left orbit) | red, on-time | PAYOFF1 RED |
| 66 | 65 | L57 | Payoff arrow (left orbit) | blue, on-time | PAYOFF1 BLUE |
| 67 | 66 | L57 | Payoff arrow (left orbit) | green, on-time | PAYOFF1 GREEN |
| 68 | 67 | - | no name or manual ID; lit only by All Lamps and the PWM test | unconfirmed | - |
| 69 | 68 | - | no name or manual ID; lit only by All Lamps and the PWM test | unconfirmed | - |
| 70 | 69 | - | no name or manual ID; lit only by All Lamps and the PWM test | unconfirmed | - |
| 71 | 70 | - | no name or manual ID; lit only by All Lamps and the PWM test | unconfirmed | - |
| 72 | 71 | - | no name or manual ID; lit only by All Lamps and the PWM test | unconfirmed | - |
| 73 | 72 | F19 | Drive Fast red car flasher (left orbit) | on-time | DRIVE FAST L |
| 74 | 73 | F15 | Coil 54, inline bottom drop retract: a coil, not a light (solenoid 54) | coil | - |
| 75 | 74 | F16 | Coil 55, inline center drop retract: a coil, not a light (solenoid 55) | coil | - |
| 76 | 75 | F17 | Coil 56, inline top drop retract: a coil, not a light (solenoid 56) | coil | - |
| 77 | 76 | - | no name or manual ID; lit only by All Lamps and the PWM test | unconfirmed | - |
| 78 | 77 | - | no name or manual ID; lit only by All Lamps and the PWM test | unconfirmed | - |
| 79 | 78 | - | no name or manual ID; lit only by All Lamps and the PWM test | unconfirmed | - |
| 80 | 79 | - | no name or manual ID; lit only by All Lamps and the PWM test | unconfirmed | - |
| 81 | 80 | F06 | Briefcase interior flasher 1 | on-time | CASE INS LT |
| 82 | 81 | F07 | Briefcase interior flasher 2 | on-time | CASE INS CEN |
| 83 | 82 | F08 | Briefcase interior flasher 3 | on-time | CASE INS RT |
| 84 | 83 | L78 | Right jet bumper | on-time | RIGHT JET |
| 85 | 84 | L79 | Center jet bumper | on-time | CENTER JET |
| 86 | 85 | L80 | Left jet bumper | on-time | LEFT JET |
| 87 | 86 | L74 | Extra Ball arrow | on-time | EXTRA BALL |
| 88 | 87 | L75 | Big Kahuna Bonus, right | on-time | KAHUNA RIGHT |
| 89 | 88 | L70 | The Shot scene (Roll Scene lane) | on-time | THE SHOT |
| 90 | 89 | F18 | Coil 57, Roll Scene drop retract: a coil, not a light (solenoid 57) | coil | - |
| 91 | 90 | F13 | Coil 52, right gate: a coil, not a light (solenoid 52) | coil | - |
| 92 | 91 | F14 | Coil 51, left gate: a coil, not a light (solenoid 51) | coil | - |
| 93 | 92 | L90 | Lock 3 (briefcase sign), green | on-time | CASE LOCK 3 |
| 94 | 93 | L89 | Lock 2 (briefcase sign), green | on-time | CASE LOCK 2 |
| 95 | 94 | L88 | Lock 1 (briefcase sign), green | on-time | CASE LOCK 1 |
| 96 | 95 | L92 | Vince sculpture spotlight | on-time | VINCENT SPOT |
| 97 | 96 | L96 | 3X (Big Kahuna Bonus sign), red | on-time | KAHUNA 3X |
| 98 | 97 | L95 | 2X (Big Kahuna Bonus sign), red | on-time | KAHUNA 2X |
| 99 | 98 | L94 | 1X (Big Kahuna Bonus sign), red | on-time | KAHUNA 1X |
| 100 | 99 | L81 | Starts Character saucer arrow 1 (left, red) | on-time | SAUCER ARROW 1 |
| 101 | 100 | L82 | Starts Character saucer arrow 2 (red) | on-time | SAUCER ARROW 2 |
| 102 | 101 | L83 | Starts Character saucer arrow 3 (center, blue) | on-time | SAUCER ARROW 3 |
| 103 | 102 | L84 | Starts Character saucer arrow 4 (red) | on-time | SAUCER ARROW 4 |
| 104 | 103 | L85 | Starts Character saucer arrow 5 (right, red) | on-time | SAUCER ARROW 5 |
| 105 | 104 | F10 | When Flashing Big Kahuna Bonus sign flasher | on-time | KAHUNA FLASHER |
| 106 | 105 | L86 | 1 (top left lane) | on-time | TOPLANE 1 |
| 107 | 106 | L87 | 2 (top right lane) | on-time | TOPLANE 2 |
| 108 | 107 | F11 | Briefcase lock exit flasher | on-time | CASE EXIT |
| 109 | 108 | L64 | Collect Character arrow (Roll Scene lane) | on-time | COLLECT CHAR |
| 110 | 109 | L65 | Roll Scene (Roll Scene lane) | on-time | ROLL SCENE |
| 111 | 110 | L66 | Twist Contest scene (Roll Scene lane) | on-time | TWIST CONTEST |
| 112 | 111 | L67 | BMF Wallet scene (Roll Scene lane) | on-time | BMF WALLET |
| 113 | 112 | L68 | Gold Watch scene (Roll Scene lane) | on-time | GOLD WATCH |
| 114 | 113 | L69 | Clean The Car scene (Roll Scene lane) | on-time | CLEAN THE CAR |
| 115 | 114 | L71 | Super Spinner (right orbit) | on-time | RIGHT SPINNER |
| 116 | 115 | F20 | Drive Fast lavender car flasher (right orbit) | on-time | DRIVE FAST R |
| 117 | 116 | L73 | Payoff arrow (right orbit) | red, on-time | PAYOFF5 RED |
| 118 | 117 | L73 | Payoff arrow (right orbit) | blue, on-time | PAYOFF5 BLUE |
| 119 | 118 | L73 | Payoff arrow (right orbit) | green, on-time | PAYOFF5 GREEN |
| 120 | 119 | F05 | Vince dancing silhouette flasher | on-time | DANCE RIGHT |
| 121 | 120 | L33 | PULP FICTION letter 1 (P) | blue, level | P BLUE |
| 122 | 121 | L33 | PULP FICTION letter 1 (P) | red, level | P RED |
| 123 | 122 | L33 | PULP FICTION letter 1 (P) | green, level | P GREEN |
| 124 | 123 | L34 | PULP FICTION letter 2 (U) | blue, level | U BLUE |
| 125 | 124 | L34 | PULP FICTION letter 2 (U) | red, level | U RED |
| 126 | 125 | L34 | PULP FICTION letter 2 (U) | green, level | U GREEN |
| 127 | 126 | L35 | PULP FICTION letter 3 (L) | blue, level | L BLUE |
| 128 | 127 | L35 | PULP FICTION letter 3 (L) | red, level | L RED |
| 129 | 128 | L35 | PULP FICTION letter 3 (L) | green, level | L GREEN |
| 130 | 129 | L36 | PULP FICTION letter 4 (P) | blue, level | P BLUE |
| 131 | 130 | L36 | PULP FICTION letter 4 (P) | red, level | P RED |
| 132 | 131 | L36 | PULP FICTION letter 4 (P) | green, level | P GREEN |
| 133 | 132 | L37 | PULP FICTION letter 5 (F) | blue, level | F BLUE |
| 134 | 133 | L37 | PULP FICTION letter 5 (F) | red, level | F RED |
| 135 | 134 | L37 | PULP FICTION letter 5 (F) | green, level | F GREEN |
| 136 | 135 | L38 | PULP FICTION letter 6 (I) | blue, level | I BLUE |
| 137 | 136 | L38 | PULP FICTION letter 6 (I) | red, level | I RED |
| 138 | 137 | L38 | PULP FICTION letter 6 (I) | green, level | I GREEN |
| 139 | 138 | L39 | PULP FICTION letter 7 (C) | blue, level | C BLUE |
| 140 | 139 | L39 | PULP FICTION letter 7 (C) | red, level | C RED |
| 141 | 140 | L39 | PULP FICTION letter 7 (C) | green, level | C GREEN |
| 142 | 141 | L40 | PULP FICTION letter 8 (T) | blue, level | T BLUE |
| 143 | 142 | L40 | PULP FICTION letter 8 (T) | red, level | T RED |
| 144 | 143 | L40 | PULP FICTION letter 8 (T) | green, level | T GREEN |
| 145 | 144 | L41 | PULP FICTION letter 9 (I) | blue, level | I BLUE |
| 146 | 145 | L41 | PULP FICTION letter 9 (I) | red, level | I RED |
| 147 | 146 | L41 | PULP FICTION letter 9 (I) | green, level | I GREEN |
| 148 | 147 | L42 | PULP FICTION letter 10 (O) | blue, level | O BLUE |
| 149 | 148 | L42 | PULP FICTION letter 10 (O) | red, level | O RED |
| 150 | 149 | L42 | PULP FICTION letter 10 (O) | green, level | O GREEN |
| 151 | 150 | L43 | PULP FICTION letter 11 (N) | blue, level | N BLUE |
| 152 | 151 | L43 | PULP FICTION letter 11 (N) | red, level | N RED |
| 153 | 152 | L43 | PULP FICTION letter 11 (N) | green, level | N GREEN |
| 154 | 153 | L63 | Payoff arrow (Roll Scene lane) | blue, level | PAYOFF4 BLUE |
| 155 | 154 | L63 | Payoff arrow (Roll Scene lane) | red, level | PAYOFF4 RED |
| 156 | 155 | L63 | Payoff arrow (Roll Scene lane) | green, level | PAYOFF4 GREEN |
| 157 | 156 | L58 | Payoff arrow (inline DTs) | blue, level | PAYOFF2 BLUE |
| 158 | 157 | L58 | Payoff arrow (inline DTs) | red, level | PAYOFF2 RED |
| 159 | 158 | L58 | Payoff arrow (inline DTs) | green, level | PAYOFF2 GREEN |
| 160 | 159 | L97 | Playfield GI, right side | green, level | G.I. 1 GREEN |
| 161 | 160 | L97 | Playfield GI, right side | red, level | G.I. 1 RED |
| 162 | 161 | L97 | Playfield GI, right side | blue, level | G.I. 1 BLUE |
| 163 | 162 | L98 | Playfield GI, left side | green, level | G.I. 2 GREEN |
| 164 | 163 | L98 | Playfield GI, left side | red, level | G.I. 2 RED |
| 165 | 164 | L98 | Playfield GI, left side | blue, level | G.I. 2 BLUE |
| 166 | 165 | L99 | GI strips: cabinet light box, Pawn Shop sign, bottom arch | green, level | G.I. 3 GREEN |
| 167 | 166 | L99 | GI strips: cabinet light box, Pawn Shop sign, bottom arch | red, level | G.I. 3 RED |
| 168 | 167 | L99 | GI strips: cabinet light box, Pawn Shop sign, bottom arch | blue, level | G.I. 3 BLUE |
| 169 | 168 | CL00 | Coin door art GI | on-time | COIN DOOR |
| 170 | 169 | CL01 | Start button light | on-time | START BUTTON |
| 171 | 170 | - | no name or manual ID; lit only by All Lamps | unconfirmed | - |
| 172 | 171 | BL00 | Jimmie backglass flasher | on-time | B BOX JIMMIE |
| 173 | 172 | BL01 | Mia backglass flasher | on-time | B BOX MIA |
| 174 | 173 | BL02 | Jules backglass flasher | on-time | B BOX JULES |
| 175 | 174 | BL03 | Vince backglass flasher | on-time | B BOX VINCENT |
| 176 | 175 | BL04 | Mr. Wolf backglass flasher | on-time | B BOX MR WOLF |
| 177 | 176 | BL05 | Jules sculpture overhead flasher | on-time | JULES OVRHEAD |
| 178 | 177 | BL06 | Match backglass light | on-time | B BOX MATCH |
| 179 | 178 | BL07 | Marsellus backglass flasher | on-time | B BOX MARSELL |
| 180 | 179 | BL08 | Butch backglass flasher | on-time | B BOX BUTCH |
| 181 | 180 | BL09 | Vince sculpture overhead flasher | on-time | VINCENT OVRHEAD |
| 182 | 181 | BL10 | Game Over backglass light | on-time | B BOX G OVER |
| 183 | 182 | BL11 | Tilt! backglass light | on-time | B BOX TILT |
| 184 | 183 | - | no name or manual ID; lit only by All Lamps | unconfirmed | - |
| 185 | 184 | BL16 | Timer backglass flasher | on-time | B BOX TIMER |
| 186 | 185 | BL17 | Upper backglass GI string | on-time | B BOX G.I.UPR |
| 187 | 186 | BL18 | Lower backglass GI string | on-time | B BOX G.I.LWR |
| 188 | 187 | - | no name or manual ID; lit only by All Lamps | unconfirmed | - |
| 189 | 188 | BL12 | Player 1 Up backglass flasher | on-time | B BOX P1 UP |
| 190 | 189 | BL13 | Player 2 Up backglass flasher | on-time | B BOX P2 UP |
| 191 | 190 | BL14 | Player 3 Up backglass flasher | on-time | B BOX P3 UP |
| 192 | 191 | BL15 | Player 4 Up backglass flasher | on-time | B BOX P4 UP |
| 193 | 192 | TL00 | Mia accent light (left) | red, level | MIA RED |
| 194 | 193 | TL00 | Mia accent light (left) | green, level | MIA GREEN |
| 195 | 194 | TL00 | Mia accent light (left) | blue, level | MIA BLUE |
| 196 | 195 | TL01 | Vince accent light (right) | red, level | VINCENT RED |
| 197 | 196 | TL01 | Vince accent light (right) | green, level | VINCENT GREEN |
| 198 | 197 | TL01 | Vince accent light (right) | blue, level | VINCENT BLUE |
| 199 | 198 | TL02 | Sign stars, right, ch 1 | level | R STARS ONE |
| 200 | 199 | TL03 | Sign stars, right, ch 2 | level | R STARS TWO |
| 201 | 200 | TL04 | Sign stars, right, ch 3 | level | R STARS THREE |
| 202 | 201 | TL05 | Sign stars, left, ch 1 | level | L STARS ONE |
| 203 | 202 | TL06 | Sign stars, left, ch 2 | level | L STARS TWO |
| 204 | 203 | TL07 | Sign stars, left, ch 3 | level | L STARS THREE |
| 205 | 204 | - | no name or manual ID; lit only by All Lamps and All 8-Bit | unconfirmed | - |
| 206 | 205 | TL08 | Car headlights, right | level | CAR RIGHT |
| 207 | 206 | TL09 | Car headlights, left | level | CAR LEFT |
| 208 | 207 | - | no name or manual ID; the attract and game drive it | unconfirmed | - |
| 209 | 208 | TL10 | Slim's sign | level | SLIMS |
| 210 | 209 | - | no name or manual ID; lit only by All Lamps and All 8-Bit | unconfirmed | - |
| 211 | 210 | TL11 | Rabbit sign | level | RABBIT |
| 212 | 211 | TL12 | Jack sign | level | JACK |
| 213 | 212 | TL13 | Rabbit character (center) | level | BUNNY |
| 214 | 213 | TL14 | Neon sign border strip | red, level | NEON RED |
| 215 | 214 | TL14 | Neon sign border strip | green, level | NEON GREEN |
| 216 | 215 | TL14 | Neon sign border strip | blue, level | NEON BLUE |
| 217 | 216 | - | an RGB light with no name or manual ID; the attract and game drive it; Color Test shows it | unconfirmed, red | - |
| 218 | 217 | - | an RGB light with no name or manual ID; the attract and game drive it; Color Test shows it | unconfirmed, green | - |
| 219 | 218 | - | an RGB light with no name or manual ID; the attract and game drive it; Color Test shows it | unconfirmed, blue | - |
| 220 | 219 | TL15 | Stage edge light strip | red, level | STAGE RED |
| 221 | 220 | TL15 | Stage edge light strip | green, level | STAGE GREEN |
| 222 | 221 | TL15 | Stage edge light strip | blue, level | STAGE BLUE |
| 223 | 222 | TL16 | Background light strip | level | BACK GROUND |
| 224 | 223 | TL17 | Vince flasher (right) | on-time | FLASHER RIGHT |
| 225 | 224 | TL18 | Mia flasher (left) | on-time | FLASHER LEFT |

Lamps 226-253 are the score displays' commas (see "The rules").
