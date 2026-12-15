# Tales of the Arabian Nights (Pedretti): the LEDs, as a table gets them

Lamps 11-88 are the Williams game's, on or off as the 1996 ROM's would be: the game lights them
through LEDs of its own, listed under "Inserts". Where several LEDs share a lamp, the lamp follows
the brightest.

The LEDs' colours come as further lamps, three to an LED - red, green and blue, 0-255 each. They are
levels, so a table gets them only when it takes lamp levels (`UseVPMModSol = 2`); with any other
setting they stay 0 and a `totan_14` table never sees them. For the colour lights in the order below,
numbered k = 0, 1, 2, ..., channel c (0 red, 1 green, 2 blue) is index i = 64 + 3k + c, and index i is
lamp (i div 8 + 1) x 10 + i mod 8 + 1. The LED is the program's own number: 0-255 the playfield board's
(FAST address 84), 256-511 the cabinet's (86), 512-639 the Neuron's (48).

| k | LED | The program's name | Lamp | Red | Green | Blue |
|---|-----|--------------------|------|-----|-------|------|
| | | **The inserts** | | | | |
| 0 | 0 | smoke 12 | 47 | 91 | 92 | 93 |
| 1 | 1 | smoke 11 | 46 | 94 | 95 | 96 |
| 2 | 2 | smoke 10 | 45 | 97 | 98 | 101 |
| 3 | 3 | bazaar a2 | 65 | 102 | 103 | 104 |
| 4 | 4 | bazaar z | 64 | 105 | 106 | 107 |
| 5 | 5 | bazaar a1 | 63 | 108 | 111 | 112 |
| 6 | 6 | bazaar b | 62 | 113 | 114 | 115 |
| 7 | 7 | make a wish | 61 | 116 | 117 | 118 |
| 8 | 32 | l eject arrow | 87 | 121 | 122 | 123 |
| 9 | 33 | magic carpet 1 | 31 | 124 | 125 | 126 |
| 10 | 34 | magic carpet 2 | 31 | 127 | 128 | 131 |
| 11 | 35 | magic carpet 3 | 31 | 132 | 133 | 134 |
| 12 | 36 | ramp symbol | 32 | 135 | 136 | 137 |
| 13 | 37 | smoke 60 | 54 | 138 | 141 | 142 |
| 14 | 38 | smoke 30 | 53 | 143 | 144 | 145 |
| 15 | 39 | smoke 15 | 52 | 146 | 147 | 148 |
| 16 | 40 | smoke 14 | 51 | 151 | 152 | 153 |
| 17 | 41 | smoke 13 | 48 | 154 | 155 | 156 |
| 18 | 42 | rloop symbol 1 | 82 | 157 | 158 | 161 |
| 19 | 43 | rloop symbol 2 | 82 | 162 | 163 | 164 |
| 20 | 44 | rloop lock 1 | 81 | 165 | 166 | 167 |
| 21 | 45 | rloop lock 2 | 81 | 168 | 171 | 172 |
| 22 | 51 | c lock | 68 | 173 | 174 | 175 |
| 23 | 64 | smoke 7 | 42 | 176 | 177 | 178 |
| 24 | 65 | smoke 8 | 43 | 181 | 182 | 183 |
| 25 | 66 | smoke 6 | 41 | 184 | 185 | 186 |
| 26 | 67 | smoke 9 | 44 | 187 | 188 | 191 |
| 27 | 68 | bazaar a3 | 66 | 192 | 193 | 194 |
| 28 | 69 | bazaar r | 67 | 195 | 196 | 197 |
| 29 | 70 | smoke 5 | 56 | 198 | 201 | 202 |
| 30 | 71 | smoke 4 | 55 | 203 | 204 | 205 |
| 31 | 72 | r cage | 57 | 206 | 207 | 208 |
| 32 | 73 | extra ball 1 | 83 | 211 | 212 | 213 |
| 33 | 74 | extra ball 2 | 83 | 214 | 215 | 216 |
| 34 | 75 | r loop tiger | 84 | 217 | 218 | 221 |
| 35 | 76 | r newton | 85 | 222 | 223 | 224 |
| 36 | 96 | l cage | 58 | 225 | 226 | 227 |
| 37 | 97 | wish 1 | 76 | 228 | 231 | 232 |
| 38 | 98 | wish 2 | 77 | 233 | 234 | 235 |
| 39 | 99 | wish 3 | 78 | 236 | 237 | 238 |
| 40 | 100 | ruby | 38 | 241 | 242 | 243 |
| 41 | 101 | l outlane | 28 | 244 | 245 | 246 |
| 42 | 107 | jewel 1 | 11 | 247 | 248 | 251 |
| 43 | 108 | jewel 2 | 12 | 252 | 253 | 254 |
| 44 | 109 | jewel 3 | 13 | 255 | 256 | 257 |
| 45 | 113 | jewel 4 | 14 | 258 | 261 | 262 |
| 46 | 114 | jewel 5 | 15 | 263 | 264 | 265 |
| 47 | 115 | jewel 6 | 16 | 266 | 267 | 268 |
| 48 | 116 | jewel 7 | 17 | 271 | 272 | 273 |
| 49 | 117 | smoke 1 | 35 | 274 | 275 | 276 |
| 50 | 118 | smoke 2 | 36 | 277 | 278 | 281 |
| 51 | 119 | smoke 3 | 37 | 282 | 283 | 284 |
| 52 | 120 | shoot again | 18 | 285 | 286 | 287 |
| 53 | 125 | r outlane | 28 | 288 | 291 | 292 |
| 54 | 128 | genie g | 22 | 293 | 294 | 295 |
| 55 | 129 | genie e | 23 | 296 | 297 | 298 |
| 56 | 130 | genie n | 24 | 301 | 302 | 303 |
| 57 | 131 | genie i | 25 | 304 | 305 | 306 |
| 58 | 132 | genie e2 | 26 | 307 | 308 | 311 |
| 59 | 133 | genie jackpot | 21 | 312 | 313 | 314 |
| 60 | 171 | rstandup symbol | 86 | 315 | 316 | 317 |
| 61 | 172 | multiball | 27 | 318 | 321 | 322 |
| 62 | 177 | ramp right | 33 | 323 | 324 | 325 |
| 63 | 178 | ramp left | 34 | 326 | 327 | 328 |
| 64 | 224 | lstandup symbol | 75 | 331 | 332 | 333 |
| 65 | 225 | lloop tiger | 74 | 334 | 335 | 336 |
| 66 | 226 | lloop harem 1 | 73 | 337 | 338 | 341 |
| 67 | 227 | lloop harem 2 | 73 | 342 | 343 | 344 |
| 68 | 228 | lloop lock 1 | 72 | 345 | 346 | 347 |
| 69 | 229 | lloop lock 2 | 72 | 348 | 351 | 352 |
| 70 | 230 | lloop symbol | 71 | 353 | 354 | 355 |
| | | **The RGB GI** | | | | |
| 71 | 102 | gi l flip b |  | 356 | 357 | 358 |
| 72 | 103 | gi l flip a |  | 361 | 362 | 363 |
| 73 | 104 | gi l sling a |  | 364 | 365 | 366 |
| 74 | 105 | gi l sling b |  | 367 | 368 | 371 |
| 75 | 121 | gi r sling a |  | 372 | 373 | 374 |
| 76 | 122 | gi r sling b |  | 375 | 376 | 377 |
| 77 | 123 | gi r flip a |  | 378 | 381 | 382 |
| 78 | 124 | gi r flip b |  | 383 | 384 | 385 |
| 79 | 164 | gi ramp e |  | 386 | 387 | 388 |
| 80 | 165 | gi ramp f |  | 391 | 392 | 393 |
| 81 | 197 | gi jetr 1 |  | 394 | 395 | 396 |
| 82 | 198 | gi jetr 2 |  | 397 | 398 | 401 |
| 83 | 199 | gi jetr 3 |  | 402 | 403 | 404 |
| 84 | 200 | gi jetr 4 |  | 405 | 406 | 407 |
| 85 | 201 | gi jetr 5 |  | 408 | 411 | 412 |
| 86 | 202 | gi jetl 1 |  | 413 | 414 | 415 |
| 87 | 203 | gi jetl 2 |  | 416 | 417 | 418 |
| 88 | 204 | gi jetl 3 |  | 421 | 422 | 423 |
| 89 | 205 | gi jetl 4 |  | 424 | 425 | 426 |
| 90 | 206 | gi jetl 5 |  | 427 | 428 | 431 |
| 91 | 207 | gi jetb 1 |  | 432 | 433 | 434 |
| 92 | 208 | gi jetb 2 |  | 435 | 436 | 437 |
| 93 | 209 | gi jetb 3 |  | 438 | 441 | 442 |
| 94 | 210 | gi jetb 4 |  | 443 | 444 | 445 |
| 95 | 211 | gi jetb 5 |  | 446 | 447 | 448 |
| 96 | 216 | gi lock f |  | 451 | 452 | 453 |
| 97 | 214 | gi rloop f |  | 454 | 455 | 456 |
| 98 | 213 | gi rloop e |  | 457 | 458 | 461 |
| 99 | 215 | gi lock e |  | 462 | 463 | 464 |
| 100 | 212 | gi lock d |  | 465 | 466 | 467 |
| | | **The genie's lamp** | | | | |
| 101 | 180 | lamp 1 |  | 468 | 471 | 472 |
| 102 | 181 | lamp 2 |  | 473 | 474 | 475 |
| 103 | 182 | lamp 3 |  | 476 | 477 | 478 |
| 104 | 183 | lamp 4 |  | 481 | 482 | 483 |
| 105 | 184 | lamp 5 |  | 484 | 485 | 486 |
| 106 | 185 | lamp 6 |  | 487 | 488 | 491 |
| 107 | 186 | lamp 7 |  | 492 | 493 | 494 |
| 108 | 187 | lamp 8 |  | 495 | 496 | 497 |
| | | **The apron, left then right** | | | | |
| 109 | 17 | apron l1 |  | 498 | 501 | 502 |
| 110 | 18 | apron l2 |  | 503 | 504 | 505 |
| 111 | 19 | apron l3 |  | 506 | 507 | 508 |
| 112 | 20 | apron l4 |  | 511 | 512 | 513 |
| 113 | 21 | apron l5 |  | 514 | 515 | 516 |
| 114 | 22 | apron r1 |  | 517 | 518 | 521 |
| 115 | 23 | apron r2 |  | 522 | 523 | 524 |
| 116 | 24 | apron r3 |  | 525 | 526 | 527 |
| 117 | 25 | apron r4 |  | 528 | 531 | 532 |
| 118 | 26 | apron r5 |  | 533 | 534 | 535 |
| | | **The ramp's stars, left, right and upper left** | | | | |
| 119 | 241 | ramp star l4 |  | 536 | 537 | 538 |
| 120 | 242 | ramp star l5 |  | 541 | 542 | 543 |
| 121 | 240 | ramp star l3 |  | 544 | 545 | 546 |
| 122 | 243 | ramp star l6 |  | 547 | 548 | 551 |
| 123 | 239 | ramp star l2 |  | 552 | 553 | 554 |
| 124 | 244 | ramp star l7 |  | 555 | 556 | 557 |
| 125 | 238 | ramp star l1 |  | 558 | 561 | 562 |
| 126 | 245 | ramp star l8 |  | 563 | 564 | 565 |
| 127 | 246 | ramp star l9 |  | 566 | 567 | 568 |
| 128 | 247 | ramp star l10 |  | 571 | 572 | 573 |
| 129 | 248 | ramp star l11 |  | 574 | 575 | 576 |
| 130 | 249 | ramp star l12 |  | 577 | 578 | 581 |
| 131 | 250 | ramp star l13 |  | 582 | 583 | 584 |
| 132 | 251 | ramp star l14 |  | 585 | 586 | 587 |
| 133 | 252 | ramp star l15 |  | 588 | 591 | 592 |
| 134 | 253 | ramp star l16 |  | 593 | 594 | 595 |
| 135 | 95 | ramp star r16 |  | 596 | 597 | 598 |
| 136 | 94 | ramp star r15 |  | 601 | 602 | 603 |
| 137 | 93 | ramp star r14 |  | 604 | 605 | 606 |
| 138 | 92 | ramp star r13 |  | 607 | 608 | 611 |
| 139 | 91 | ramp star r12 |  | 612 | 613 | 614 |
| 140 | 90 | ramp star r11 |  | 615 | 616 | 617 |
| 141 | 89 | ramp star r10 |  | 618 | 621 | 622 |
| 142 | 88 | ramp star r9 |  | 623 | 624 | 625 |
| 143 | 87 | ramp star r8 |  | 626 | 627 | 628 |
| 144 | 80 | ramp star r1 |  | 631 | 632 | 633 |
| 145 | 86 | ramp star r7 |  | 634 | 635 | 636 |
| 146 | 81 | ramp star r2 |  | 637 | 638 | 641 |
| 147 | 82 | ramp star r3 |  | 642 | 643 | 644 |
| 148 | 85 | ramp star r6 |  | 645 | 646 | 647 |
| 149 | 83 | ramp star r4 |  | 648 | 651 | 652 |
| 150 | 84 | ramp star r5 |  | 653 | 654 | 655 |
| 151 | 141 | ramp star ul2 |  | 656 | 657 | 658 |
| 152 | 142 | ramp star ul3 |  | 661 | 662 | 663 |
| 153 | 140 | ramp star ul1 |  | 664 | 665 | 666 |
| 154 | 143 | ramp star ul4 |  | 667 | 668 | 671 |
| 155 | 144 | ramp star ul5 |  | 672 | 673 | 674 |
| 156 | 145 | ramp star ul6 |  | 675 | 676 | 677 |
| 157 | 146 | ramp star ul7 |  | 678 | 681 | 682 |
| 158 | 147 | ramp star ul8 |  | 683 | 684 | 685 |
| 159 | 148 | ramp star ul9 |  | 686 | 687 | 688 |
| 160 | 149 | ramp star ul10 |  | 691 | 692 | 693 |
| 161 | 150 | ramp star ul11 |  | 694 | 695 | 696 |
| 162 | 151 | ramp star ul12 |  | 697 | 698 | 701 |
| | | **The remake's own playfield lights** | | | | |
| 163 | 60 | skill shot |  | 702 | 703 | 704 |
| 164 | 217 | genie eyes |  | 705 | 706 | 707 |
| 165 | 16 | l outlane sw | 28 | 708 | 711 | 712 |
| 166 | 127 | r outlane sw | 28 | 713 | 714 | 715 |
| | | **The back panel's features** | | | | |
| 167 | 484 |  |  | 716 | 717 | 718 |
| 168 | 485 |  |  | 721 | 722 | 723 |
| 169 | 486 |  |  | 724 | 725 | 726 |
| 170 | 487 |  |  | 727 | 728 | 731 |
| 171 | 488 |  |  | 732 | 733 | 734 |
| 172 | 489 |  |  | 735 | 736 | 737 |
| | | **Strips: the average colour of their LEDs** | | | | |
| 173 | 256-319 | the left side strip | | 738 | 741 | 742 |
| 174 | 320-383 | the right side strip | | 743 | 744 | 745 |
| 175 | 384-483 | the back panel | | 746 | 747 | 748 |
| 176 | 576-605 | the left back strip | | 751 | 752 | 753 |
| 177 | 608-637 | the right back strip | | 754 | 755 | 756 |
| 178 | 512-541 | the backglass | | 757 | 758 | 761 |
| 179 | 544-560 | the speakers | | 762 | 763 | 764 |

The rest have outputs of their own: the flashers' LEDs are solenoids 16-20 and 22-28, the white
playfield GI's are GI string 0, the genie's lamp's level is GI string 1, and the back panel's white
ones are GI string 2.
