// license:BSD-3-Clause

// PinMAME Spooky subsystem - an ATmega328P: see avr328p.h. Written from Microchip's data sheet and instruction set manual

#include "avr328p.h"

#include <algorithm>
#include <cstring>

namespace {

enum : uint8_t {
	BAD, NOP, MOVW, MULS, MULSU, FMUL, FMULS, FMULSU, CPC, SBC, ADD, CPSE, CP, SUB, ADC, AND, EOR, OR, MOV, CPI, SBCI, SUBI, ORI, ANDI, LDI,
	LDDY, LDDZ, STDY, STDZ, LDS, STS, LDX, LDXP, LDMX, LDYP, LDMY, LDZP, LDMZ, STX, STXP, STMX, STYP, STMY, STZP, STMZ, LPM0, LPM, LPMP,
	PUSH, POP, COM, NEG, SWAP, INC, ASR, LSR, ROR, DEC, BSET, BCLR, IJMP, ICALL, RET, RETI, SLEEP, WDR, SPM, JMP, CALL, ADIW, SBIW,
	CBI, SBIC, SBI, SBIS, MUL, IN_, OUT_, RJMP, RCALL, BRBS, BRBC, BLD, BST, SBRC, SBRS
};

enum { C = 1, Z = 2, N = 4, V = 8, S = 16, H = 32, T = 64, I = 128 };

// the registers in the data space
enum : uint16_t {
	PINB = 0x23, PIND = 0x29, TIFR0 = 0x35, TIFR1 = 0x36, EECR = 0x3F, EEDR = 0x40, EEARL = 0x41, EEARH = 0x42, TCCR0B = 0x45, TCNT0 = 0x46,
	SPSR = 0x4D, SPDR = 0x4E, SREG = 0x5F, TIMSK0 = 0x6E, TIMSK1 = 0x6F, ADCL = 0x78, ADCH = 0x79, ADCSRA = 0x7A, TCCR1A = 0x80, TCCR1B = 0x81,
	TCNT1L = 0x84, TCNT1H = 0x85, ICR1L = 0x86, OCR1AL = 0x88, OCR1BL = 0x8A, UCSR0A = 0xC0, UCSR0B = 0xC1, UBRR0L = 0xC4, UDR0 = 0xC6
};

enum { V_TIMER1_COMPA = 11, V_TIMER1_COMPB = 12, V_TIMER1_OVF = 13, V_TIMER0_OVF = 16, V_USART_RX = 18, V_USART_UDRE = 19, V_USART_TX = 20 };

const uint64_t NEVER = ~uint64_t(0);
const uint64_t LED_ONE = 8;          // a pulse longer than 0.5 us is a 1 (0.25-0.4 us a 0, 0.7-0.9 us a 1)
const uint64_t LED_LONGEST = 48;     // longer than 3 us: no LED's bit
const uint64_t LED_LATCH = 800;      // 50 us low: the end of a picture

unsigned prescale(uint8_t cs)
{
	static const unsigned by[8] = { 0, 1, 8, 64, 256, 1024, 0, 0 };
	return by[cs & 7];
}

int hex(char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'A' && c <= 'F' ? c - 'A' + 10 : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1; }

} // namespace

bool avr328p::load_hex(const char *text, size_t size, std::string &error)
{
	std::vector<uint8_t> flash(0x8000, 0xFF);
	uint32_t base = 0;
	bool any = false, end = false;
	for (size_t at = 0; at < size && !end;) {
		if (text[at] != ':') { at++; continue; }
		std::vector<uint8_t> r;
		for (at++; at + 1 < size && hex(text[at]) >= 0 && hex(text[at + 1]) >= 0; at += 2) r.push_back(uint8_t(hex(text[at]) << 4 | hex(text[at + 1])));
		uint8_t sum = 0;
		for (uint8_t b : r) sum = uint8_t(sum + b);
		if (r.size() < 5 || r.size() != size_t(r[0]) + 5 || sum) { error = "the firmware is no Intel HEX: a record's length or sum is wrong"; return false; }
		const uint32_t a = base + (uint32_t(r[1]) << 8 | r[2]);
		switch (r[3]) {
		case 0:
			if (a + r[0] > flash.size()) { error = "the firmware is larger than the chip"; return false; }
			std::copy(r.begin() + 4, r.end() - 1, flash.begin() + a);
			any = true;
			break;
		case 1: end = true; break;
		case 2: base = (uint32_t(r[4]) << 8 | r[5]) << 4; break;
		case 4: base = (uint32_t(r[4]) << 8 | r[5]) << 16; break;
		default: break;
		}
	}
	if (!any || !end) { error = "the firmware is no Intel HEX: no data or no end"; return false; }
	m_flash = flash;
	const size_t words = flash.size() / 2;
	m_code.resize(words);
	for (size_t i = 0; i < words; i++) {
		const size_t n = (i + 1) % words;
		m_code[i] = decode(uint16_t(flash[2 * i] | flash[2 * i + 1] << 8), uint16_t(flash[2 * n] | flash[2 * n + 1] << 8));
	}
	std::fill(std::begin(m_eeprom), std::end(m_eeprom), uint8_t(0xFF));
	reset();
	return true;
}

avr328p::insn avr328p::decode(uint16_t w, uint16_t next)
{
	insn o = { BAD, 0, 0, 0, 0 };
	const uint8_t d5 = uint8_t(w >> 4 & 31), r5 = uint8_t((w & 15) | (w >> 5 & 16));
	const uint8_t d4 = uint8_t(16 + (w >> 4 & 15)), k8 = uint8_t((w & 15) | (w >> 4 & 0xF0));
	auto dr = [&](uint8_t op) { o.op = op; o.d = d5; o.r = r5; };
	auto dk = [&](uint8_t op) { o.op = op; o.d = d4; o.k = k8; };
	switch (w >> 12) {
	case 0x0:
		switch (w >> 8 & 15) {
		case 0: if (w == 0) o.op = NOP; break;
		case 1: o.op = MOVW; o.d = uint8_t((w >> 4 & 15) * 2); o.r = uint8_t((w & 15) * 2); break;
		case 2: o.op = MULS; o.d = d4; o.r = uint8_t(16 + (w & 15)); break;
		case 3: {
			static const uint8_t kind[4] = { MULSU, FMUL, FMULS, FMULSU };
			o.op = kind[(w >> 6 & 2) | (w >> 3 & 1)];
			o.d = uint8_t(16 + (w >> 4 & 7));
			o.r = uint8_t(16 + (w & 7));
			break;
		}
		case 4: case 5: case 6: case 7: dr(CPC); break;
		case 8: case 9: case 10: case 11: dr(SBC); break;
		default: dr(ADD); break;
		}
		break;
	case 0x1: { static const uint8_t op[4] = { CPSE, CP, SUB, ADC }; dr(op[w >> 10 & 3]); break; }
	case 0x2: { static const uint8_t op[4] = { AND, EOR, OR, MOV }; dr(op[w >> 10 & 3]); break; }
	case 0x3: dk(CPI); break;
	case 0x4: dk(SBCI); break;
	case 0x5: dk(SUBI); break;
	case 0x6: dk(ORI); break;
	case 0x7: dk(ANDI); break;
	case 0xE: dk(LDI); break;
	case 0x8: case 0xA:
		o.op = w & 0x200 ? (w & 8 ? STDY : STDZ) : (w & 8 ? LDDY : LDDZ);
		o.d = d5;
		o.k = uint16_t((w & 7) | (w >> 7 & 0x18) | (w >> 8 & 0x20));
		break;
	case 0x9:
		switch (w >> 9 & 7) {
		case 0: { // loads
			static const uint8_t op[16] = { LDS, LDZP, LDMZ, BAD, LPM, LPMP, BAD, BAD, BAD, LDYP, LDMY, BAD, LDX, LDXP, LDMX, POP };
			o.op = op[w & 15];
			o.d = d5;
			break;
		}
		case 1: { // stores
			static const uint8_t op[16] = { STS, STZP, STMZ, BAD, BAD, BAD, BAD, BAD, BAD, STYP, STMY, BAD, STX, STXP, STMX, PUSH };
			o.op = op[w & 15];
			o.d = d5;
			break;
		}
		case 2:
			o.d = d5;
			switch (w & 15) {
			case 0: o.op = COM; break;
			case 1: o.op = NEG; break;
			case 2: o.op = SWAP; break;
			case 3: o.op = INC; break;
			case 5: o.op = ASR; break;
			case 6: o.op = LSR; break;
			case 7: o.op = ROR; break;
			case 10: o.op = DEC; break;
			case 8:
				if (!(w & 0x100)) { o.op = w & 0x80 ? BCLR : BSET; o.k = uint16_t(1 << (w >> 4 & 7)); break; }
				switch (w) {
				case 0x9508: o.op = RET; break;
				case 0x9518: o.op = RETI; break;
				case 0x9588: o.op = SLEEP; break;
				case 0x9598: o.op = NOP; break;   // BREAK, with no debugger there
				case 0x95A8: o.op = WDR; break;
				case 0x95C8: o.op = LPM0; break;
				case 0x95E8: o.op = SPM; break;
				default: break;
				}
				break;
			case 9:
				if (w == 0x9409) o.op = IJMP;
				else if (w == 0x9509) o.op = ICALL;
				break;
			case 12: case 13: o.op = JMP; break;
			case 14: case 15: o.op = CALL; break;
			default: break;
			}
			break;
		case 3:
			o.op = w & 0x100 ? SBIW : ADIW;
			o.d = uint8_t(24 + (w >> 3 & 6));
			o.k = uint16_t((w & 15) | (w >> 2 & 0x30));
			break;
		case 4: case 5: {
			static const uint8_t op[4] = { CBI, SBIC, SBI, SBIS };
			o.op = op[w >> 8 & 3];
			o.k = uint16_t(0x20 + (w >> 3 & 31));
			o.r = uint8_t(1 << (w & 7));
			break;
		}
		default: dr(MUL); break;
		}
		break;
	case 0xB: o.op = w & 0x800 ? OUT_ : IN_; o.d = d5; o.k = uint16_t(0x20 + ((w & 15) | (w >> 5 & 0x30))); break;
	case 0xC: case 0xD: o.op = w & 0x1000 ? RCALL : RJMP; o.k = uint16_t((w & 0xFFF) | (w & 0x800 ? 0xF000 : 0)); break;
	case 0xF:
		if (!(w & 0x800)) { o.op = w & 0x400 ? BRBC : BRBS; o.r = uint8_t(1 << (w & 7)); o.k = uint16_t((w >> 3 & 0x7F) | (w & 0x200 ? 0xFF80 : 0)); }
		else if (!(w & 8)) {
			static const uint8_t op[4] = { BLD, BST, SBRC, SBRS };
			o.op = op[w >> 9 & 3];
			o.d = d5;
			o.r = uint8_t(1 << (w & 7));
		}
		break;
	default: break;
	}
	if (o.op == LDS || o.op == STS || o.op == JMP || o.op == CALL) { o.two = 1; o.k = next; }
	return o;
}

void avr328p::reset()
{
	std::memset(m_data, 0, sizeof(m_data));
	m_data[UCSR0A] = 0x20;
	m_data[0xC2] = 0x06;
	set_sp(0x08FF);
	m_pc = 0;
	m_sreg = 0;
	m_now = 0;
	m_check = m_hold = false;
	m_bad = 0;
	m_t0_at = m_t1_at = 0;
	m_t1 = 0;
	m_rx.clear();
	m_rx_byte = 0;
	m_rx_at = 0;
	m_tx_busy = m_adc_busy = false;
	m_sent.clear();
	for (chain &c : m_chain) c = chain();
	next_event();
}

/* ---- the serial port ---- */

uint32_t avr328p::byte_cycles() const
{
	const uint32_t ubrr = (m_data[UBRR0L] | m_data[UBRR0L + 1] << 8) & 0x0FFF;
	return 10 * (ubrr + 1) * (m_data[UCSR0A] & 0x02 ? 8 : 16);
}

uint32_t avr328p::baud() const
{
	return m_data[UCSR0B] & 0x10 ? uint32_t(HZ * 10 / byte_cycles()) : 0;
}

void avr328p::receive(const uint8_t *data, size_t size)
{
	if (!size) return;
	if (m_rx.empty()) m_rx_at = std::max(m_rx_at, m_now + byte_cycles());
	m_rx.insert(m_rx.end(), data, data + size);
	next_event();
}

void avr328p::take_sent(std::vector<uint8_t> &out)
{
	out.insert(out.end(), m_sent.begin(), m_sent.end());
	m_sent.clear();
}

/* ---- the timers ---- */

void avr328p::timer0_sync()
{
	const unsigned by = prescale(m_data[TCCR0B]);
	if (!by) { m_t0_at = m_now; return; }
	const uint64_t n = (m_now - m_t0_at) / by;
	if (!n) return;
	m_t0_at += n * by;
	const uint64_t at = m_data[TCNT0] + n;
	if (at > 0xFF) m_data[TIFR0] |= 1;
	m_data[TCNT0] = uint8_t(at);
}

unsigned avr328p::timer1_top() const
{
	const unsigned ocr = unsigned(m_data[OCR1AL] | m_data[OCR1AL + 1] << 8), icr = unsigned(m_data[ICR1L] | m_data[ICR1L + 1] << 8);
	switch ((m_data[TCCR1A] & 3) | (m_data[TCCR1B] >> 1 & 12)) {
	case 1: case 5: return 0xFF;
	case 2: case 6: return 0x1FF;
	case 3: case 7: return 0x3FF;
	case 4: case 9: case 11: case 15: return ocr ? ocr : 1;
	case 8: case 10: case 12: case 14: return icr ? icr : 1;
	default: return 0xFFFF;
	}
}

// timer 1's count goes up, or in the phase-correct modes up and down; its overflow is at the bottom there, at the top else
void avr328p::timer1_sync()
{
	const unsigned by = prescale(m_data[TCCR1B]);
	if (!by) { m_t1_at = m_now; return; }
	uint64_t n = (m_now - m_t1_at) / by;
	if (!n) return;
	m_t1_at += n * by;
	const unsigned mode = (m_data[TCCR1A] & 3) | (m_data[TCCR1B] >> 1 & 12), top = timer1_top();
	const bool both = (mode >= 1 && mode <= 3) || (mode >= 8 && mode <= 11);
	const uint32_t period = both ? 2 * top : top + 1;
	const unsigned oca = unsigned(m_data[OCR1AL] | m_data[OCR1AL + 1] << 8), ocb = unsigned(m_data[OCR1BL] | m_data[OCR1BL + 1] << 8);
	if (m_t1 >= period) m_t1 %= period;
	const uint64_t from = m_t1, to = from + n;
	auto passed = [&](uint32_t at) { return (to >= at ? (to - at) / period + 1 : 0) > (from >= at ? (from - at) / period + 1 : 0); };
	if (passed(period)) m_data[TIFR1] |= mode == 4 || mode == 12 ? 0 : 1;
	if (oca <= top && (passed(oca) || (both && passed(period - oca)))) m_data[TIFR1] |= 2;
	if (ocb <= top && (passed(ocb) || (both && passed(period - ocb)))) m_data[TIFR1] |= 4;
	m_t1 = uint32_t(to % period);
	const uint32_t count = both && m_t1 > top ? period - m_t1 : m_t1;
	m_data[TCNT1L] = uint8_t(count);
	m_data[TCNT1H] = uint8_t(count >> 8);
}

/* ---- time ---- */

void avr328p::events()
{
	timer0_sync();
	timer1_sync();
	// a byte arrives, once the last one is taken: the line waits rather than lose it
	if (!m_rx.empty() && m_now >= m_rx_at && (m_data[UCSR0B] & 0x10) && !(m_data[UCSR0A] & 0x80)) {
		m_rx_byte = m_rx.front();
		m_rx.pop_front();
		m_data[UCSR0A] |= 0x80;
		m_rx_at = m_now + byte_cycles();
	}
	if (m_tx_busy && m_now >= m_tx_at) { m_tx_busy = false; m_data[UCSR0A] |= 0x60; }
	if (m_adc_busy && m_now >= m_adc_at) { m_adc_busy = false; m_data[ADCSRA] = uint8_t((m_data[ADCSRA] & ~0x40) | 0x10); }
	m_check = true;
	next_event();
}

void avr328p::next_event()
{
	uint64_t due = NEVER;
	if (const unsigned by = prescale(m_data[TCCR0B])) due = m_t0_at + uint64_t(256 - m_data[TCNT0]) * by;
	if (const unsigned by = m_data[TIMSK1] & 7 ? prescale(m_data[TCCR1B]) : 0) {
		// each of its interrupts is looked for this often: a count past its place is found by timer1_sync
		due = std::min(due, m_t1_at + uint64_t(by) * 16);
	}
	if (!m_rx.empty() && (m_data[UCSR0B] & 0x10) && !(m_data[UCSR0A] & 0x80)) due = std::min(due, std::max(m_rx_at, m_now + 1));
	if (m_tx_busy) due = std::min(due, m_tx_at);
	if (m_adc_busy) due = std::min(due, m_adc_at);
	m_due = due;
}

void avr328p::interrupt(int vector)
{
	push(uint8_t(m_pc));
	push(uint8_t(m_pc >> 8));
	m_sreg &= uint8_t(~I);
	m_pc = uint16_t(2 * vector);
	m_now += 4;
}

void avr328p::run(uint64_t until)
{
	if (m_code.empty()) return;
	while (m_now < until && !m_bad) {
		if (m_now >= m_due) events();
		if (m_check && !m_hold) {
			m_check = false;
			if (m_sreg & I) {
				const uint8_t t1 = m_data[TIFR1] & m_data[TIMSK1], u = m_data[UCSR0A], ue = m_data[UCSR0B];
				m_check = true;   // another may wait behind it
				if (t1 & 2) { m_data[TIFR1] &= uint8_t(~2); interrupt(V_TIMER1_COMPA); }
				else if (t1 & 4) { m_data[TIFR1] &= uint8_t(~4); interrupt(V_TIMER1_COMPB); }
				else if (t1 & 1) { m_data[TIFR1] &= uint8_t(~1); interrupt(V_TIMER1_OVF); }
				else if (m_data[TIFR0] & m_data[TIMSK0] & 1) { m_data[TIFR0] &= uint8_t(~1); interrupt(V_TIMER0_OVF); }
				else if ((u & 0x80) && (ue & 0x80)) interrupt(V_USART_RX);
				else if ((u & 0x20) && (ue & 0x20)) interrupt(V_USART_UDRE);
				else if ((u & 0x40) && (ue & 0x40)) { m_data[UCSR0A] &= uint8_t(~0x40); interrupt(V_USART_TX); }
				else m_check = false;
			}
		}
		m_hold = false;
		step();
	}
}

/* ---- the pins ---- */

bool avr328p::pin(int number) const
{
	if (number < 0 || number >= PINS) return false;
	const uint16_t port = number < 8 ? PIND : number < 14 ? PINB : PINB + 3;
	const uint8_t bit = uint8_t(1 << (number < 8 ? number : number < 14 ? number - 8 : number - 14));
	return (m_data[port + 1] & bit) && (m_data[port + 2] & bit);
}

void avr328p::drive(int port, uint8_t was, uint8_t is)
{
	uint8_t moved = uint8_t(was ^ is);
	for (int b = 0; moved; b++, moved >>= 1)
		if (moved & 1) {
			const int n = port == 0 ? 8 + b : port == 1 ? 14 + b : b;
			if (port == 2 || b < 6) edge(m_chain[n], is >> b & 1);   // PB6 and PB7 are the crystal's, PC6 the reset
		}
}

void avr328p::latch(chain &c)
{
	if (c.bits || c.building.empty()) { c.building.clear(); c.bits = 0; return; }   // a picture is whole bytes
	c.shown.swap(c.building);
	c.building.clear();
	c.pictures++;
}

void avr328p::edge(chain &c, bool high)
{
	c.high = high;
	if (high) {
		if (m_now - c.fell >= LED_LATCH) latch(c);
		c.rose = m_now;
		return;
	}
	const uint64_t was = m_now - c.rose;
	c.fell = m_now;
	if (was > LED_LONGEST) {
		c.building.clear();
		c.bits = 0;
		return;
	}
	c.byte = uint8_t(c.byte << 1 | (was > LED_ONE ? 1 : 0));
	if (++c.bits == 8) { c.building.push_back(c.byte); c.bits = 0; }
}

const std::vector<uint8_t> &avr328p::led_bytes(int number)
{
	chain &c = m_chain[number];
	if (!c.high && m_now - c.fell >= LED_LATCH && !c.building.empty()) latch(c);
	return c.shown;
}

/* ---- the data space ---- */

uint8_t avr328p::read(uint16_t a)
{
	if (a >= 0x100 || a < 0x20) return m_data[a & 0xFFF];
	switch (a) {
	case PINB: case PINB + 3: case PIND:
		return uint8_t((m_data[a + 1] & m_data[a + 2]) | (uint8_t(~m_data[a + 1]) & m_data[a + 2]));   // an output reads what it drives, an input its pull-up
	case TCNT0: case TIFR0: timer0_sync(); return m_data[a];
	case TCNT1L: case TCNT1H: case TIFR1: timer1_sync(); return m_data[a];
	case SREG: return m_sreg;
	case UDR0: {
		const uint8_t v = m_rx_byte;
		m_data[UCSR0A] &= uint8_t(~0x80);
		next_event();
		return v;
	}
	case SPSR: return uint8_t(m_data[a] | 0x80);
	default: return m_data[a];
	}
}

void avr328p::write(uint16_t a, uint8_t v)
{
	if (a >= 0x100 || a < 0x20) { m_data[a & 0xFFF] = v; return; }
	switch (a) {
	case PINB: case PINB + 3: case PIND: v = uint8_t(m_data[a + 2] ^ v); a += 2;   // a 1 written to PINx turns the port's bit
	// fall through
	case PINB + 2: case PINB + 5: case PIND + 2: {
		const uint8_t dir = m_data[a - 1], was = uint8_t(m_data[a] & dir);
		m_data[a] = v;
		if (was != (v & dir)) drive((a - PINB) / 3, was, uint8_t(v & dir));
		return;
	}
	case PINB + 1: case PINB + 4: case PIND + 1: {
		const uint8_t port = m_data[a + 1], was = uint8_t(m_data[a] & port);
		m_data[a] = v;
		if (was != (v & port)) drive((a - PINB) / 3, was, uint8_t(v & port));
		return;
	}
	case TIFR0: timer0_sync(); m_data[a] &= uint8_t(~v); return;
	case TIFR1: timer1_sync(); m_data[a] &= uint8_t(~v); return;
	case TCCR0B: case TCNT0: timer0_sync(); m_data[a] = v; next_event(); return;
	case TCCR1A: case TCCR1B: case TIMSK1: case OCR1AL: case OCR1AL + 1: case OCR1BL: case OCR1BL + 1: case ICR1L: case ICR1L + 1:
		timer1_sync();
		m_data[a] = v;
		m_check = true;
		next_event();
		return;
	case TCNT1L: case TCNT1H: timer1_sync(); m_data[a] = v; m_t1 = uint32_t(m_data[TCNT1L] | m_data[TCNT1H] << 8); next_event(); return;
	case TIMSK0: m_data[a] = v; m_check = true; return;
	case SREG: m_sreg = v; m_check = true; return;
	case UCSR0A: m_data[a] = uint8_t((m_data[a] & 0xFC & ~(v & 0x40)) | (v & 3)); return;
	case UCSR0B: m_data[a] = v; m_check = true; next_event(); return;
	case UDR0:
		// one byte goes out and one waits: told apart only by when the next is taken
		m_sent.push_back(v);
		m_tx_at = (m_tx_busy ? m_tx_at : m_now) + byte_cycles();
		m_tx_busy = true;
		m_data[UCSR0A] &= uint8_t(~0x60);
		next_event();
		return;
	case EECR:
		if (v & 1) m_data[EEDR] = m_eeprom[(m_data[EEARL] | m_data[EEARH] << 8) & 1023];
		if ((v & 2) && (m_data[EECR] & 4)) { m_eeprom[(m_data[EEARL] | m_data[EEARH] << 8) & 1023] = m_data[EEDR]; v = 0; }
		m_data[a] = uint8_t(v & 0x3C);
		return;
	case SPDR: m_data[a] = 0; return;                    // nothing on the SPI port
	case 0xBC: m_data[a] = uint8_t(v & 0x7F); return;     // nor on the two-wire one
	case ADCSRA:
		m_data[a] = uint8_t((v & ~0x10) | (m_data[a] & 0x10 & ~v));
		if ((v & 0xC0) == 0xC0 && !m_adc_busy) {
			m_adc_busy = true;
			m_adc_at = m_now + 13 * (uint64_t(1) << std::max(1, v & 7));
			// an open input: near the middle, its last bits never the same (the firmware seeds its random numbers with it)
			const unsigned level = 0x180 + unsigned((m_now * 0x9E3779B1u) >> 24 & 0x7F);
			m_data[ADCL] = uint8_t(level);
			m_data[ADCH] = uint8_t(level >> 8);
			next_event();
		}
		return;
	default: m_data[a] = v; return;
	}
}

/* ---- the instructions ---- */

void avr328p::skip()
{
	const insn &n = m_code[m_pc & (m_code.size() - 1)];
	m_pc = uint16_t(m_pc + 1 + n.two);
	m_now += 1 + n.two;
}

void avr328p::step()
{
	const insn &o = m_code[m_pc & (m_code.size() - 1)];
	uint8_t *const R = m_data;
	const uint16_t at = m_pc;
	m_pc = uint16_t(m_pc + 1 + o.two);
	unsigned cycles = 1;
	uint8_t f = m_sreg;

	auto signs = [&](uint8_t r, bool v) {
		f &= uint8_t(~(N | V | S));
		if (r & 0x80) f |= N;
		if (v) f |= V;
		if (((r & 0x80) != 0) != v) f |= S;
	};
	auto logic = [&](uint8_t r) { signs(r, false); f = uint8_t(r ? f & ~Z : f | Z); };
	auto add = [&](uint8_t a, uint8_t b, unsigned c) {
		const unsigned s = a + b + c;
		const uint8_t r = uint8_t(s);
		signs(r, ((a ^ r) & (b ^ r) & 0x80) != 0);
		f = uint8_t((f & ~(Z | C | H)) | (r ? 0 : Z) | (s > 0xFF ? C : 0) | ((a & 15) + (b & 15) + c > 15 ? H : 0));
		return r;
	};
	auto sub = [&](uint8_t a, uint8_t b, unsigned c, bool keep_z) {
		const int s = int(a) - int(b) - int(c);
		const uint8_t r = uint8_t(s);
		signs(r, ((a ^ b) & (a ^ r) & 0x80) != 0);
		const uint8_t z = keep_z ? uint8_t(r ? 0 : f & Z) : uint8_t(r ? 0 : Z);
		f = uint8_t((f & ~(Z | C | H)) | z | (s < 0 ? C : 0) | (int(a & 15) - int(b & 15) - int(c) < 0 ? H : 0));
		return r;
	};
	auto shifted = [&](uint8_t r, uint8_t was) {
		f &= uint8_t(~(C | Z | N | V | S));
		if (was & 1) f |= C;
		if (!r) f |= Z;
		if (r & 0x80) f |= N;
		const bool n = (f & N) != 0, c = (f & C) != 0;
		if (n != c) f |= V;
		if (n != ((f & V) != 0)) f |= S;
		return r;
	};
	auto product = [&](int p, bool twice) {
		const uint16_t v = uint16_t(p), r = twice ? uint16_t(v << 1) : v;
		set_pair(0, r);
		f = uint8_t((f & ~(C | Z)) | (v & 0x8000 ? C : 0) | (r ? 0 : Z));
		cycles = 2;
	};
	auto store = [&](uint16_t p, uint8_t v) { m_now++; write(p, v); f = m_sreg; };   // in its second cycle; it may be to SREG
	auto call = [&](uint16_t to) { push(uint8_t(m_pc)); push(uint8_t(m_pc >> 8)); m_pc = to; };

	switch (o.op) {
	case NOP: case WDR: case SPM: break;
	case SLEEP: if (m_due != NEVER && m_due > m_now) m_now = m_due; break;
	case MOVW: R[o.d] = R[o.r]; R[o.d + 1] = R[o.r + 1]; break;
	case MULS: product(int8_t(R[o.d]) * int8_t(R[o.r]), false); break;
	case MULSU: product(int8_t(R[o.d]) * int(R[o.r]), false); break;
	case FMUL: product(int(R[o.d]) * int(R[o.r]), true); break;
	case FMULS: product(int8_t(R[o.d]) * int8_t(R[o.r]), true); break;
	case FMULSU: product(int8_t(R[o.d]) * int(R[o.r]), true); break;
	case MUL: product(int(R[o.d]) * int(R[o.r]), false); break;
	case CPC: sub(R[o.d], R[o.r], f & C, true); break;
	case SBC: R[o.d] = sub(R[o.d], R[o.r], f & C, true); break;
	case ADD: R[o.d] = add(R[o.d], R[o.r], 0); break;
	case ADC: R[o.d] = add(R[o.d], R[o.r], f & C); break;
	case CPSE: if (R[o.d] == R[o.r]) skip(); break;
	case CP: sub(R[o.d], R[o.r], 0, false); break;
	case SUB: R[o.d] = sub(R[o.d], R[o.r], 0, false); break;
	case AND: logic(R[o.d] &= R[o.r]); break;
	case EOR: logic(R[o.d] ^= R[o.r]); break;
	case OR: logic(R[o.d] |= R[o.r]); break;
	case MOV: R[o.d] = R[o.r]; break;
	case CPI: sub(R[o.d], uint8_t(o.k), 0, false); break;
	case SBCI: R[o.d] = sub(R[o.d], uint8_t(o.k), f & C, true); break;
	case SUBI: R[o.d] = sub(R[o.d], uint8_t(o.k), 0, false); break;
	case ORI: logic(R[o.d] |= uint8_t(o.k)); break;
	case ANDI: logic(R[o.d] &= uint8_t(o.k)); break;
	case LDI: R[o.d] = uint8_t(o.k); break;
	case LDDY: R[o.d] = read(uint16_t(pair(28) + o.k)); cycles = 2; break;
	case LDDZ: R[o.d] = read(uint16_t(pair(30) + o.k)); cycles = 2; break;
	case STDY: store(uint16_t(pair(28) + o.k), R[o.d]); break;
	case STDZ: store(uint16_t(pair(30) + o.k), R[o.d]); break;
	case LDS: R[o.d] = read(o.k); cycles = 2; break;
	case STS: store(o.k, R[o.d]); break;
	case LDX: R[o.d] = read(pair(26)); cycles = 2; break;
	case LDXP: { const uint16_t p = pair(26); set_pair(26, uint16_t(p + 1)); R[o.d] = read(p); cycles = 2; break; }
	case LDMX: { const uint16_t p = uint16_t(pair(26) - 1); set_pair(26, p); R[o.d] = read(p); cycles = 2; break; }
	case LDYP: { const uint16_t p = pair(28); set_pair(28, uint16_t(p + 1)); R[o.d] = read(p); cycles = 2; break; }
	case LDMY: { const uint16_t p = uint16_t(pair(28) - 1); set_pair(28, p); R[o.d] = read(p); cycles = 2; break; }
	case LDZP: { const uint16_t p = pair(30); set_pair(30, uint16_t(p + 1)); R[o.d] = read(p); cycles = 2; break; }
	case LDMZ: { const uint16_t p = uint16_t(pair(30) - 1); set_pair(30, p); R[o.d] = read(p); cycles = 2; break; }
	case STX: store(pair(26), R[o.d]); break;
	case STXP: { const uint16_t p = pair(26); store(p, R[o.d]); set_pair(26, uint16_t(p + 1)); break; }
	case STMX: { const uint16_t p = uint16_t(pair(26) - 1); set_pair(26, p); store(p, R[o.d]); break; }
	case STYP: { const uint16_t p = pair(28); store(p, R[o.d]); set_pair(28, uint16_t(p + 1)); break; }
	case STMY: { const uint16_t p = uint16_t(pair(28) - 1); set_pair(28, p); store(p, R[o.d]); break; }
	case STZP: { const uint16_t p = pair(30); store(p, R[o.d]); set_pair(30, uint16_t(p + 1)); break; }
	case STMZ: { const uint16_t p = uint16_t(pair(30) - 1); set_pair(30, p); store(p, R[o.d]); break; }
	case LPM0: R[0] = m_flash[pair(30) & 0x7FFF]; cycles = 3; break;
	case LPM: R[o.d] = m_flash[pair(30) & 0x7FFF]; cycles = 3; break;
	case LPMP: { const uint16_t p = pair(30); set_pair(30, uint16_t(p + 1)); R[o.d] = m_flash[p & 0x7FFF]; cycles = 3; break; }
	case PUSH: push(R[o.d]); cycles = 2; break;
	case POP: R[o.d] = pop(); cycles = 2; break;
	case COM: { const uint8_t r = uint8_t(~R[o.d]); logic(r); f |= C; R[o.d] = r; break; }
	case NEG: { const uint8_t a = R[o.d]; R[o.d] = sub(0, a, 0, false); break; }
	case SWAP: R[o.d] = uint8_t(R[o.d] << 4 | R[o.d] >> 4); break;
	case INC: { const uint8_t r = ++R[o.d]; signs(r, r == 0x80); f = uint8_t(r ? f & ~Z : f | Z); break; }
	case DEC: { const uint8_t r = --R[o.d]; signs(r, r == 0x7F); f = uint8_t(r ? f & ~Z : f | Z); break; }
	case ASR: { const uint8_t a = R[o.d]; R[o.d] = shifted(uint8_t(a >> 1 | (a & 0x80)), a); break; }
	case LSR: { const uint8_t a = R[o.d]; R[o.d] = shifted(uint8_t(a >> 1), a); break; }
	case ROR: { const uint8_t a = R[o.d]; R[o.d] = shifted(uint8_t(a >> 1 | (f & C ? 0x80 : 0)), a); break; }
	case BSET: if ((o.k & I) && !(f & I)) m_check = m_hold = true; f |= uint8_t(o.k); break;
	case BCLR: f &= uint8_t(~o.k); break;
	case IJMP: m_pc = pair(30); cycles = 2; break;
	case ICALL: call(pair(30)); cycles = 3; break;
	case RET: case RETI: {
		const uint8_t high = pop(), low = pop();
		m_pc = uint16_t(high << 8 | low);
		cycles = 4;
		if (o.op == RETI) { f |= I; m_check = m_hold = true; }
		break;
	}
	case JMP: m_pc = o.k; cycles = 3; break;
	case CALL: call(o.k); cycles = 4; break;
	case RJMP: m_pc = uint16_t(m_pc + o.k); cycles = 2; break;
	case RCALL: call(uint16_t(m_pc + o.k)); cycles = 3; break;
	case ADIW: case SBIW: {
		const uint16_t a = pair(o.d), r = uint16_t(o.op == ADIW ? a + o.k : a - o.k);
		set_pair(o.d, r);
		const bool up = o.op == ADIW, v = up ? !(a & 0x8000) && (r & 0x8000) : (a & 0x8000) && !(r & 0x8000);
		const bool c = up ? (a & 0x8000) && !(r & 0x8000) : !(a & 0x8000) && (r & 0x8000);
		signs(uint8_t(r >> 8), v);
		f = uint8_t((f & ~(Z | C)) | (r ? 0 : Z) | (c ? C : 0));
		cycles = 2;
		break;
	}
	case CBI: m_now++; if (o.k == PINB || o.k == PINB + 3 || o.k == PIND) break; write(o.k, uint8_t(read(o.k) & ~o.r)); break;
	case SBI:   // of a register of flags and of PINx, only the bit named
		m_now++;
		write(o.k, o.k == PINB || o.k == PINB + 3 || o.k == PIND || (o.k >= TIFR0 && o.k <= 0x3C) ? o.r : uint8_t(read(o.k) | o.r));
		break;
	case SBIC: if (!(read(o.k) & o.r)) skip(); break;
	case SBIS: if (read(o.k) & o.r) skip(); break;
	case IN_: R[o.d] = read(o.k); break;
	case OUT_: if (o.k == SREG) { f = R[o.d]; m_check = true; } else write(o.k, R[o.d]); break;
	case BRBS: if (f & o.r) { m_pc = uint16_t(m_pc + o.k); cycles = 2; } break;
	case BRBC: if (!(f & o.r)) { m_pc = uint16_t(m_pc + o.k); cycles = 2; } break;
	case BLD: R[o.d] = uint8_t(f & T ? R[o.d] | o.r : R[o.d] & ~o.r); break;
	case BST: f = uint8_t(R[o.d] & o.r ? f | T : f & ~T); break;
	case SBRC: if (!(R[o.d] & o.r)) skip(); break;
	case SBRS: if (R[o.d] & o.r) skip(); break;
	default: m_bad = 0x10000u | at; m_pc = at; break;
	}
	m_sreg = f;
	m_now += cycles;
}
