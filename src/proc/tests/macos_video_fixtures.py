#!/usr/bin/env python3
# license:BSD-3-Clause
"""Tiny synthetic videos for offline tests; no game data.

Generated from solid red 16x16 VP9 frames (three frames at 5 fps), with
opaque, fixed alpha and changing alpha (32, 128, 224), and a solid red
1920x1080 H.264 MP4 (60 frames at 30 fps). Compressed and base85 encoded
to keep the fixtures small and avoid an FFmpeg executable at test time.
"""
import base64
import zlib

_DATA = {
    "synthetic.webm": """
c-
oV4y}x+AQ(GgW({~{L)X3uWxsk)EsiizMDc7mJk;$pGkx3%BA)S!{1eo*%eP@^K^4;AXyt+lyb7flan#P3?o><7bY#
{H3@9rKTPblPYdhnViMiU5ECU`ecvWZFZ4a6LVNCsK~kgGOnUEkQu@8say(Cd>}mS$$GXK1EpXkZZTh{|{A>~Ls00M
-U_{`GZG*ZEy<WGp_~QQr{4f7L|v*qlZNrLA+COY>4X8X4MJ!{WmNESnn{l^-
{^aKApp@L<A*MuA<80<#*KLN~O8?rdZXeb>kU^C=Sp11K;Y8j6b-
Bp+x<KQYU7al5OZv%iaLkV`wNdy0#1B_HTcM%bKwVkxrf89>#^K-ESjAk_*vnMq{@6}n{wmgy%Jx-RZ;2@P@#@$~m|
X`gIhU<F2cW(H8eAn&}b^w#r6hQ+HJ85kOxJe!>u7(Ot3W3W(>k?>+*Fi2ov5ZM3!yX^Y^|NqC|2NIvO4lpd9+{kc(
p^d>|(j0~W1_ovY1_mbwpdjM}sG#2is30hcC+_aw+{m!K3z(EXHZkt{(8vq`6+gZW
""",
    "alpha.webm": """
c-oV4y}x+AQ(GgW({~{L)X3uWxsk)EsiizMDc7mJk;$pGkx3%BA)S!{1elfy`pz!d<-
5B(cy)`Y=gPF;HH`})Jh6~<*+AY6-`zbxo>0i)^x!p3j1~~COz>`?WE0bbHxP3eA{l4}K(5-
Pb$w$qzmtP+L$6O_S(=%#o}rnZp@BiTBP!pev%{h309YHy`M1|WT^Dq{k+Jw_#}upAnNcn`^XD`&C~ck7T$-
2C(a6x&8WtZGVA<TrsQkFOh5Pj(h6htNGz#o$6qwb>6nvnOF?2&q=uRN@u8|SuTP6kuP=Giz6c;Z@KG2YUVwUUTc2_
@Ve;3yvmv&S)6&K%1KG2<vus!|6Qe@RLfU1*$s*OxQsuglFlgbJzbju1X(@!jPUEJXk8sr$_>F?*#KH0#)3XJs344{
BP-g#T8!<pxe3=8frT-^wCS(9h869dBshHnfODl!sY3=9Sd3=9JM|9_WV|NsC0`1?TOlhy%-(uM1ntp$2$=?V-
D3JMH0>zn`o|NUy~kLoKx^?OR#eRCKVY+5+Ek>LbG8-
v57ISc^|49p4)3{DQE3#Toc0y3x{P2zXce+#f4#tBe8eh+ZyflGk&fKt}P-Tj*z8Mb!;Q}D+o#(f_enE`MZ^#c
""",
    "changing.webm": """
c-oV4y}x+AQ(GgW({~{L)X3uWxsk)EsiizMDc7mJk;$pGkx3%BA)S!{1eg{G`pz!d<-
5B(cy)`Y=gPF;HH`})Jh6~<*+AY6-`zbxo>0i)^x!p3j1~~COz>`?WD`@@8;Cg!kqoo~AXjbDy1ucQ-
^szZq1Pv|EX~YV&(KWI(7+(v5tZ-K+2PQ10IUt<{M+lGt_!-}$XI-|BP&wGzgoe9e@-
KV($+c6rFkhGjSOwAVew%Bmd%Zf%8#2{xL+S)crax{qrk34fmw}A!3P={LpQX9?gUcr8W~}}Wny3e1&BjKaq)uW0}b
gXX1OkIclC4jcX17JX-
9Qaaq+F>1Kr68+tW`hMOHlns5%*_+Q<Z?S|KMhsjQ$vx2(W2{lr4o#T_o8L5?Aw{(dg)lMM{4z(~)`016o7owt=b9D
Cl#u;B8-)r~-xHF-8WF)(~!_{LzNA|v6&z+jNTz#y>y|99E-
|NsAwzYionX&qoFUATDJLZFA1&cUVOkBbAtg3SvjH!_@HXk&1gG>0L8fq_|pfx*e4bm8=6Q$d<1fFwRJIxsNs05vg4
GyHD)Z?RxIP!r<>s3yM$a80w9%>-$h0?}mM0MT^v|G!5GV2z+OHF0<U=0=9?UBI;av59fthel=q4V&uK
""",
    "red.mp4": """
c-rk*Pm3fq98LF(?i>VH*o9GMA?hl!Y}Zs(|6v@aaK>S=1qD6q9z<zVmDE(xm8zN~-P66N0X>KxKw<izSN#GDf-naU
dJ%8B;$Z|4y(oL}B(%R&Pt%!E_a+`T>6hdsd3i~GNuLTKgkv=>Q(16?>PXj+eKL$ZUbZ}h&`K;AL+Hv5r$m9~=EDz7
r?3BT<JZrBzT3U?!S(O(-
KT&1edKpqxPhZWFzj{OSTud#$6>SGaoYq2x(*1|Uw!SyON|!ZxwQ*Q$|4xpEy{7mVugLzZ8m(@Z$oFIRJpmnesFN$3
{%RAjO0!s_SW?(PNH}Qnxa%`k;_dSk&r}ziv^1V4^tLqMbr=6P55DwlWZ)RZeh*>ni4DrAut!0atv}Pdx8d@<AMYV%
+nF0J?*7u^aRQGSm1SVl!$_p9!&MH5-iJ735t!;28|SuXrDt#8KJj}oCUsj-Scovr0SKjpO!G`)L_5t6>%(?o}>~16
J+4EaaI(4l0d6B@AR?E(ugfOT%3z)jVR?r>3yWRVj?3Tg8ncY2r}+P1usdpBM6QXB+bDBgo0>IEC^@X>VTzti7J8h*
%*cczdfftp61ZRGGaN42HLBduY)3(OmwKDAQCa=Aw)vQ5*mTubX>fzmk(U01GLmWRZT`g=XoGfu`+1kw1lw2<w4Y2a
7Fupiw+T5U1jgRyZPArsJ?pd7;XQtfmX&ZfAznlZ{HeNSXfwCSXfwCSXfwCSXfwCSXfwCSXlh0IME-Wc8>6~hf9CDG
rn!`x34Yup}{{k__4uH7JPyXjt#zTaKnFM_)iS~iQzvn{ErO(Bg6m5@VEPaK=!|UnHR+n`Z7LDC_0mtenIHMH>id*7
O8etb-ulg?wji1`+^dr5ByEluhv}pyBn;F?!V4It$X1RPP9=quQIA6)N3r0YBA%~x0+kO!)Z!@U{24UeGBpk-Tb0zG
!mML`H24XYbtN)Pr+T1(~N0NJ>+Q~1GzNhm8rSSt8_NDMg@zFV>~ht8J_X_Q&NQ)@Xw@@)X;pYzkdHqDB$35>@JY*T
ygmo(07`S-*P<H#aSBa&(y}0)#(&U7gW2o7muHt{)ismgZlg0$;w9`)-
LK>(Z$m7y?3tF&~oziqhEslVo79qx&xgrg-
V=;SN$}1mZ}Q<e5YI0t%DX$WcKU427S@FzO7kZTZXaQXYb^RfsWP#lp$tOVZ=xOeZv7&`q{q0Syk)wr1?bQSqoB@nf
XE*>Fj^-%qObQhF2)5CRa}h-bxH_#p~#|@)!5$Xln
""",
}


def video(name):
    return zlib.decompress(base64.b85decode("".join(_DATA[name].split())))
