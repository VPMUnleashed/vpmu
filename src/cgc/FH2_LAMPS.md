# FunHouse 2.0 (Pedretti): the topper's LEDs, as a table gets them

Lamps 11-88 are the Williams FunHouse's, on or off as `fh_l9`'s, and GI strings 0-4 its five strings,
in both of the kit's games (src/wpc/cgcfh2.c's header comment lists every number).

The kit's topper is lit by LEDs on the FAST expansion board: the program sets each one's colour over
`/dev/ttyACM2` (`RS@AC:<led><rrggbb>`, and `RA@AC:<rrggbb>` for all of them). Their colours come as
further lamps, three to an LED - red, green and blue, 0-255 each, as the program sent them. They are
levels, so a table gets them only when it takes lamp levels (`UseVPMModSol = 2`, or
`Controller.SolMask(2) = 2` before `Run`); with any other setting they stay 0 and a table written for
`fh_l9` never sees them.

For the LEDs in the order below, numbered k = 0, 1, 2, ..., channel c (0 red, 1 green, 2 blue) is
index i = 64 + 3k + c, and index i is lamp (i div 8 + 1) x 10 + i mod 8 + 1, as lamps 11-88 are
numbered (no lamp ends in 9 or 0). The program's four groups, 72 LEDs, are lamps 91-358; LED 31 follows
as 361-363.

A table that takes levels gets lamp numbers up to 363, so its lamp arrays must reach that far. The
fader in the FunHouse tables we know (`Lampz`) is sized for 140 lamps: one of those tables set to
take levels would stop at the first topper lamp past 140.

LED is the number on the wire, the board's own (0-127); the program's number is the one its code
uses, one more.

| k | LED | The program's number | Red | Green | Blue |
|---|-----|----------------------|-----|-------|------|
| | | **Rudy** | | | |
| 0 | 32 | 33 | 91 | 92 | 93 |
| 1 | 33 | 34 | 94 | 95 | 96 |
| 2 | 34 | 35 | 97 | 98 | 101 |
| 3 | 35 | 36 | 102 | 103 | 104 |
| 4 | 36 | 37 | 105 | 106 | 107 |
| 5 | 37 | 38 | 108 | 111 | 112 |
| 6 | 38 | 39 | 113 | 114 | 115 |
| 7 | 39 | 40 | 116 | 117 | 118 |
| 8 | 40 | 41 | 121 | 122 | 123 |
| 9 | 41 | 42 | 124 | 125 | 126 |
| 10 | 42 | 43 | 127 | 128 | 131 |
| 11 | 43 | 44 | 132 | 133 | 134 |
| 12 | 44 | 45 | 135 | 136 | 137 |
| 13 | 45 | 46 | 138 | 141 | 142 |
| 14 | 46 | 47 | 143 | 144 | 145 |
| 15 | 47 | 48 | 146 | 147 | 148 |
| | | **The monkey** | | | |
| 16 | 64 | 65 | 151 | 152 | 153 |
| 17 | 65 | 66 | 154 | 155 | 156 |
| 18 | 66 | 67 | 157 | 158 | 161 |
| 19 | 67 | 68 | 162 | 163 | 164 |
| 20 | 68 | 69 | 165 | 166 | 167 |
| 21 | 69 | 70 | 168 | 171 | 172 |
| 22 | 70 | 71 | 173 | 174 | 175 |
| 23 | 71 | 72 | 176 | 177 | 178 |
| 24 | 72 | 73 | 181 | 182 | 183 |
| 25 | 73 | 74 | 184 | 185 | 186 |
| 26 | 74 | 75 | 187 | 188 | 191 |
| 27 | 75 | 76 | 192 | 193 | 194 |
| 28 | 76 | 77 | 195 | 196 | 197 |
| 29 | 77 | 78 | 198 | 201 | 202 |
| 30 | 78 | 79 | 203 | 204 | 205 |
| 31 | 79 | 80 | 206 | 207 | 208 |
| | | **The sausage** | | | |
| 32 | 80 | 81 | 211 | 212 | 213 |
| 33 | 81 | 82 | 214 | 215 | 216 |
| 34 | 82 | 83 | 217 | 218 | 221 |
| 35 | 83 | 84 | 222 | 223 | 224 |
| 36 | 84 | 85 | 225 | 226 | 227 |
| 37 | 85 | 86 | 228 | 231 | 232 |
| 38 | 86 | 87 | 233 | 234 | 235 |
| 39 | 87 | 88 | 236 | 237 | 238 |
| 40 | 88 | 89 | 241 | 242 | 243 |
| 41 | 89 | 90 | 244 | 245 | 246 |
| 42 | 90 | 91 | 247 | 248 | 251 |
| 43 | 91 | 92 | 252 | 253 | 254 |
| 44 | 92 | 93 | 255 | 256 | 257 |
| 45 | 93 | 94 | 258 | 261 | 262 |
| 46 | 94 | 95 | 263 | 264 | 265 |
| 47 | 95 | 96 | 266 | 267 | 268 |
| | | **The flames** | | | |
| 48 | 96 | 97 | 271 | 272 | 273 |
| 49 | 97 | 98 | 274 | 275 | 276 |
| 50 | 98 | 99 | 277 | 278 | 281 |
| 51 | 99 | 100 | 282 | 283 | 284 |
| 52 | 100 | 101 | 285 | 286 | 287 |
| 53 | 101 | 102 | 288 | 291 | 292 |
| 54 | 102 | 103 | 293 | 294 | 295 |
| 55 | 103 | 104 | 296 | 297 | 298 |
| 56 | 104 | 105 | 301 | 302 | 303 |
| 57 | 105 | 106 | 304 | 305 | 306 |
| 58 | 106 | 107 | 307 | 308 | 311 |
| 59 | 107 | 108 | 312 | 313 | 314 |
| 60 | 108 | 109 | 315 | 316 | 317 |
| 61 | 109 | 110 | 318 | 321 | 322 |
| 62 | 110 | 111 | 323 | 324 | 325 |
| 63 | 111 | 112 | 326 | 327 | 328 |
| 64 | 112 | 113 | 331 | 332 | 333 |
| 65 | 113 | 114 | 334 | 335 | 336 |
| 66 | 114 | 115 | 337 | 338 | 341 |
| 67 | 115 | 116 | 342 | 343 | 344 |
| 68 | 116 | 117 | 345 | 346 | 347 |
| 69 | 117 | 118 | 348 | 351 | 352 |
| 70 | 118 | 119 | 353 | 354 | 355 |
| 71 | 119 | 120 | 356 | 357 | 358 |
| | | **Lit only by the light shows** | | | |
| 72 | 31 | 32 | 361 | 362 | 363 |

## Notes

- **LED 31.** The program lights its groups (Rudy, the monkey, the sausage, the flames) through
  routines of its own, and those never touch LED 31; its light shows do: 458 of their frames set
  it, and of the 338 that set LED 32 too, 225 give it another colour. Whether the topper has an
  LED there the program does not tell; lamps 361-363 carry it either way.
- **What the board was last told.** A colour stays until the program sends another, as on the board.
  The lamps follow the program's writes as PinMAME looks at them, once a frame.

## How this was checked

- **The program's own code.** `pinterface` sets an LED through one routine, which writes
  `RS@AC:` and the LED's number less one in hex, then the colour: its four group routines run
  0x21-0x30, 0x41-0x50, 0x51-0x60 and 0x61-0x78, so wire 32-47, 64-79, 80-95 and 96-119. Every LED
  number its light shows spell out is in those, or is 0x20 (LED 31).
- **Through the plugin, as a table reads it**, on Windows and Linux, a new machine each time, 1.4.5's
  FunHouse code against this build: Rudy's Nightmare for 90 s (the trough full, a game started, the
  Steps and both flippers), and the classic game for 100 s.
  - With `SolMask(2) = 2` all 219 lamps change (lamp 91 took 27 levels in that time, and 361-363
    lit in the light shows); lamps 11-88, the GI and the coils changed as with 1.4.5: the same
    lamps at the same levels, the counts within what two runs of one build differ by.
  - With `SolMask(2) = 1` (`UseVPMModSol = 1`, as the FunHouse tables we know set) no lamp past 88
    ever changes, as with 1.4.5.
  - In the classic game the program lights the topper too: its four groups white, the whole game.
- **Through libpinmame** (`cgc_lptest --lamps`), on both: the same, at the same speed as 1.4.5 (59
  frames a second on Windows, 57 on Linux) and with the same sound (loudness and peaks, no clipping);
  at VPX's pace on Windows, no gaps in it either.
