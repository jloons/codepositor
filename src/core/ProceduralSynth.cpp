/*
 * ProceduralSynth.cpp - Math/floatbeat/bytebeat expression renderer to WAV samples
 *
 * Copyright (c) 2026 Codepositor Contributors
 *
 * This file is part of Codepositor - https://github.com/jloons/codepositor
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 2 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * General Public License for more details.
 *
 * You should have received a copy of the GNU General Public
 * License along with this program (see COPYING); if not, write to the
 * Free Software Foundation, Inc., 51 Franklin Street, Fifth Floor,
 * Boston, MA 02110-1301 USA.
 *
 */

#include "ProceduralSynth.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <memory>
#include <numbers>
#include <string>
#include <vector>

#include <QDir>
#include <QFileInfo>

#include <sndfile.h>

namespace lmms
{

namespace
{

struct EvalContext
{
	double t = 0.0;
	double i = 0.0;
	double sr = 44100.0;
	double dur = 1.0;
	double f = 220.0;
	uint32_t rngState = 1337u;
	// Paul Kellet pink noise filter state
	double pinkB0 = 0.0;
	double pinkB1 = 0.0;
	double pinkB2 = 0.0;
	double pinkB3 = 0.0;
	double pinkB4 = 0.0;
	double pinkB5 = 0.0;
	double pinkB6 = 0.0;

	double nextNoise()
	{
		// Deterministic xorshift32 in [-1, 1]
		uint32_t x = rngState;
		x ^= x << 13;
		x ^= x >> 17;
		x ^= x << 5;
		rngState = x;
		return (static_cast<double>(x) / 2147483647.5) - 1.0;
	}

	double nextPink()
	{
		const double white = nextNoise();
		pinkB0 = 0.99886 * pinkB0 + white * 0.0555179;
		pinkB1 = 0.99332 * pinkB1 + white * 0.0750759;
		pinkB2 = 0.96900 * pinkB2 + white * 0.1538520;
		pinkB3 = 0.86650 * pinkB3 + white * 0.3104856;
		pinkB4 = 0.55000 * pinkB4 + white * 0.5329522;
		pinkB5 = -0.7616 * pinkB5 - white * 0.0168980;
		const double out = (pinkB0 + pinkB1 + pinkB2 + pinkB3 + pinkB4 + pinkB5 + pinkB6 + white * 0.5362) * 0.11;
		pinkB6 = white * 0.115926;
		return std::clamp(out, -1.0, 1.0);
	}
};

struct ExprNode
{
	virtual ~ExprNode() = default;
	virtual double eval(EvalContext& ctx) const = 0;
};

using ExprPtr = std::unique_ptr<ExprNode>;

struct ConstNode final : ExprNode
{
	double val;
	explicit ConstNode(double v) : val(v) {}
	double eval(EvalContext&) const override { return val; }
};

struct VarNode final : ExprNode
{
	enum class Kind { T, I, SR, Dur, F };
	Kind kind;
	explicit VarNode(Kind k) : kind(k) {}
	double eval(EvalContext& ctx) const override
	{
		switch (kind)
		{
		case Kind::T: return ctx.t;
		case Kind::I: return ctx.i;
		case Kind::SR: return ctx.sr;
		case Kind::Dur: return ctx.dur;
		case Kind::F: return ctx.f;
		}
		return 0.0;
	}
};

struct UnaryNode final : ExprNode
{
	char op;
	ExprPtr child;
	UnaryNode(char o, ExprPtr c) : op(o), child(std::move(c)) {}
	double eval(EvalContext& ctx) const override
	{
		const double v = child->eval(ctx);
		if (op == '-') { return -v; }
		if (op == '!') { return v == 0.0 ? 1.0 : 0.0; }
		if (op == '~') { return static_cast<double>(~static_cast<int64_t>(v)); }
		return v;
	}
};

struct BinaryNode final : ExprNode
{
	enum class Op
	{
		Add, Sub, Mul, Div, Mod, Pow,
		BitAnd, BitOr, BitXor, Shl, Shr,
		Lt, Le, Gt, Ge, Eq, Ne
	};
	Op op;
	ExprPtr lhs;
	ExprPtr rhs;
	BinaryNode(Op o, ExprPtr l, ExprPtr r) : op(o), lhs(std::move(l)), rhs(std::move(r)) {}
	double eval(EvalContext& ctx) const override
	{
		const double a = lhs->eval(ctx);
		const double b = rhs->eval(ctx);
		switch (op)
		{
		case Op::Add: return a + b;
		case Op::Sub: return a - b;
		case Op::Mul: return a * b;
		case Op::Div: return b != 0.0 ? a / b : 0.0;
		case Op::Mod: return b != 0.0 ? std::fmod(a, b) : 0.0;
		case Op::Pow: return std::pow(a, b);
		case Op::BitAnd: return static_cast<double>(static_cast<int64_t>(a) & static_cast<int64_t>(b));
		case Op::BitOr: return static_cast<double>(static_cast<int64_t>(a) | static_cast<int64_t>(b));
		case Op::BitXor: return static_cast<double>(static_cast<int64_t>(a) ^ static_cast<int64_t>(b));
		case Op::Shl:
		{
			const int shift = std::clamp(static_cast<int>(b), 0, 62);
			return static_cast<double>(static_cast<int64_t>(a) << shift);
		}
		case Op::Shr:
		{
			const int shift = std::clamp(static_cast<int>(b), 0, 62);
			return static_cast<double>(static_cast<int64_t>(a) >> shift);
		}
		case Op::Lt: return a < b ? 1.0 : 0.0;
		case Op::Le: return a <= b ? 1.0 : 0.0;
		case Op::Gt: return a > b ? 1.0 : 0.0;
		case Op::Ge: return a >= b ? 1.0 : 0.0;
		case Op::Eq: return a == b ? 1.0 : 0.0;
		case Op::Ne: return a != b ? 1.0 : 0.0;
		}
		return 0.0;
	}
};

struct TernaryNode final : ExprNode
{
	ExprPtr cond;
	ExprPtr thenBranch;
	ExprPtr elseBranch;
	TernaryNode(ExprPtr c, ExprPtr t, ExprPtr e)
		: cond(std::move(c)), thenBranch(std::move(t)), elseBranch(std::move(e))
	{
	}
	double eval(EvalContext& ctx) const override
	{
		return cond->eval(ctx) != 0.0 ? thenBranch->eval(ctx) : elseBranch->eval(ctx);
	}
};

struct CallNode final : ExprNode
{
	std::string fn;
	std::vector<ExprPtr> args;
	// Cytomic TPT SVF state for lp()/hp()/bp() expression filters
	mutable double ic1eq = 0.0;
	mutable double ic2eq = 0.0;
	CallNode(std::string f, std::vector<ExprPtr> a) : fn(std::move(f)), args(std::move(a)) {}

	static double wrapPhase(double x)
	{
		double p = std::fmod(x, 1.0);
		if (p < 0.0) { p += 1.0; }
		return p;
	}

	double stepSvf(double v0, double cutoffHz, double qVal, double sr, int mode) const
	{
		const double fc = std::clamp(cutoffHz, 10.0, sr * 0.45);
		const double q = std::clamp(qVal, 0.25, 20.0);
		const double g = std::tan(std::numbers::pi * fc / sr);
		const double k = 1.0 / q;
		const double a1 = 1.0 / (1.0 + g * (g + k));
		const double a2 = g * a1;
		const double a3 = g * a2;
		const double v3 = v0 - ic2eq;
		const double v1 = a1 * ic1eq + a2 * v3;
		const double v2 = ic2eq + a2 * ic1eq + a3 * v3;
		ic1eq = 2.0 * v1 - ic1eq;
		ic2eq = 2.0 * v2 - ic2eq;
		if (mode == 0) { return v2; }            // low-pass
		if (mode == 1) { return v0 - k * v1 - v2; } // high-pass
		return v1;                               // band-pass
	}

	double eval(EvalContext& ctx) const override
	{
		auto arg = [&](std::size_t idx, double def = 0.0) -> double
		{
			return idx < args.size() ? args[idx]->eval(ctx) : def;
		};

		if (fn == "sin") { return std::sin(arg(0)); }
		if (fn == "cos") { return std::cos(arg(0)); }
		if (fn == "tan") { return std::tan(arg(0)); }
		if (fn == "tanh") { return std::tanh(arg(0)); }
		if (fn == "atan") { return std::atan(arg(0)); }
		if (fn == "exp") { return std::exp(arg(0)); }
		if (fn == "log") { return std::log(std::max(1e-12, arg(0))); }
		if (fn == "sqrt") { return std::sqrt(std::max(0.0, arg(0))); }
		if (fn == "abs") { return std::fabs(arg(0)); }
		if (fn == "floor") { return std::floor(arg(0)); }
		if (fn == "ceil") { return std::ceil(arg(0)); }
		if (fn == "min") { return std::min(arg(0), arg(1)); }
		if (fn == "max") { return std::max(arg(0), arg(1)); }
		if (fn == "clamp") { return std::clamp(arg(0), arg(1, -1.0), arg(2, 1.0)); }
		if (fn == "mod")
		{
			const double b = arg(1, 1.0);
			return b != 0.0 ? std::fmod(arg(0), b) : 0.0;
		}
		if (fn == "pow") { return std::pow(arg(0), arg(1, 1.0)); }
		if (fn == "sinew") { return std::sin(2.0 * std::numbers::pi * arg(0)); }
		if (fn == "saww") { return 2.0 * wrapPhase(arg(0)) - 1.0; }
		if (fn == "squarew") { return wrapPhase(arg(0)) < 0.5 ? 1.0 : -1.0; }
		if (fn == "trianglew")
		{
			const double p = wrapPhase(arg(0));
			return p < 0.5 ? (4.0 * p - 1.0) : (3.0 - 4.0 * p);
		}
		if (fn == "noise") { return ctx.nextNoise(); }
		if (fn == "pink") { return ctx.nextPink(); }
		if (fn == "lp") { return stepSvf(arg(0), arg(1, 1200.0), arg(2, 0.7071), ctx.sr, 0); }
		if (fn == "hp") { return stepSvf(arg(0), arg(1, 200.0), arg(2, 0.7071), ctx.sr, 1); }
		if (fn == "bp") { return stepSvf(arg(0), arg(1, 1000.0), arg(2, 1.4), ctx.sr, 2); }
		if (fn == "env")
		{
			const double att = std::max(1e-5, arg(0, 0.005));
			const double dec = std::max(1e-5, arg(1, 0.25));
			if (ctx.t < att) { return ctx.t / att; }
			return std::exp(-(ctx.t - att) / dec);
		}
		if (fn == "bytebeat")
		{
			const int v = static_cast<int>(static_cast<int64_t>(arg(0)) & 0xFF);
			return (static_cast<double>(v) / 127.5) - 1.0;
		}
		return 0.0;
	}
};

class ExprParser
{
public:
	explicit ExprParser(const std::string& src) : m_src(src) {}

	ExprPtr parse(QString& errorOut)
	{
		m_error.clear();
		ExprPtr node = parseTernary();
		skipWs();
		if (m_error.isEmpty() && m_pos < m_src.size())
		{
			m_error = QStringLiteral("Unexpected token at position %1: '%2'")
				.arg(m_pos + 1)
				.arg(QString::fromUtf8(m_src.substr(m_pos, 12).c_str()));
		}
		errorOut = m_error;
		return m_error.isEmpty() ? std::move(node) : nullptr;
	}

private:
	void skipWs()
	{
		while (m_pos < m_src.size() && std::isspace(static_cast<unsigned char>(m_src[m_pos])))
		{
			++m_pos;
		}
	}

	bool match(const char* tok)
	{
		skipWs();
		const std::size_t len = std::char_traits<char>::length(tok);
		if (m_pos + len <= m_src.size() && m_src.compare(m_pos, len, tok) == 0)
		{
			m_pos += len;
			return true;
		}
		return false;
	}

	ExprPtr parseTernary()
	{
		ExprPtr cond = parseBitOr();
		if (match("?"))
		{
			ExprPtr t = parseTernary();
			if (!match(":"))
			{
				m_error = QStringLiteral("Expected ':' in ternary expression");
				return nullptr;
			}
			ExprPtr e = parseTernary();
			return std::make_unique<TernaryNode>(std::move(cond), std::move(t), std::move(e));
		}
		return cond;
	}

	ExprPtr parseBitOr()
	{
		ExprPtr lhs = parseBitXor();
		while (match("|"))
		{
			lhs = std::make_unique<BinaryNode>(BinaryNode::Op::BitOr, std::move(lhs), parseBitXor());
		}
		return lhs;
	}

	ExprPtr parseBitXor()
	{
		ExprPtr lhs = parseBitAnd();
		while (true)
		{
			skipWs();
			if (m_pos + 3 <= m_src.size() && m_src.compare(m_pos, 3, "xor") == 0
				&& (m_pos + 3 == m_src.size() || !std::isalnum(static_cast<unsigned char>(m_src[m_pos + 3]))))
			{
				m_pos += 3;
				lhs = std::make_unique<BinaryNode>(BinaryNode::Op::BitXor, std::move(lhs), parseBitAnd());
			}
			else
			{
				break;
			}
		}
		return lhs;
	}

	ExprPtr parseBitAnd()
	{
		ExprPtr lhs = parseCompare();
		while (match("&"))
		{
			lhs = std::make_unique<BinaryNode>(BinaryNode::Op::BitAnd, std::move(lhs), parseCompare());
		}
		return lhs;
	}

	ExprPtr parseCompare()
	{
		ExprPtr lhs = parseShift();
		while (true)
		{
			if (match("<=")) { lhs = std::make_unique<BinaryNode>(BinaryNode::Op::Le, std::move(lhs), parseShift()); }
			else if (match(">=")) { lhs = std::make_unique<BinaryNode>(BinaryNode::Op::Ge, std::move(lhs), parseShift()); }
			else if (match("==")) { lhs = std::make_unique<BinaryNode>(BinaryNode::Op::Eq, std::move(lhs), parseShift()); }
			else if (match("!=")) { lhs = std::make_unique<BinaryNode>(BinaryNode::Op::Ne, std::move(lhs), parseShift()); }
			else
			{
				skipWs();
				if (m_pos < m_src.size() && m_src[m_pos] == '<'
					&& (m_pos + 1 >= m_src.size() || m_src[m_pos + 1] != '<'))
				{
					++m_pos;
					lhs = std::make_unique<BinaryNode>(BinaryNode::Op::Lt, std::move(lhs), parseShift());
				}
				else if (m_pos < m_src.size() && m_src[m_pos] == '>'
					&& (m_pos + 1 >= m_src.size() || m_src[m_pos + 1] != '>'))
				{
					++m_pos;
					lhs = std::make_unique<BinaryNode>(BinaryNode::Op::Gt, std::move(lhs), parseShift());
				}
				else
				{
					break;
				}
			}
		}
		return lhs;
	}

	ExprPtr parseShift()
	{
		ExprPtr lhs = parseAddSub();
		while (true)
		{
			if (match("<<")) { lhs = std::make_unique<BinaryNode>(BinaryNode::Op::Shl, std::move(lhs), parseAddSub()); }
			else if (match(">>")) { lhs = std::make_unique<BinaryNode>(BinaryNode::Op::Shr, std::move(lhs), parseAddSub()); }
			else { break; }
		}
		return lhs;
	}

	ExprPtr parseAddSub()
	{
		ExprPtr lhs = parseMulDiv();
		while (true)
		{
			if (match("+")) { lhs = std::make_unique<BinaryNode>(BinaryNode::Op::Add, std::move(lhs), parseMulDiv()); }
			else if (match("-")) { lhs = std::make_unique<BinaryNode>(BinaryNode::Op::Sub, std::move(lhs), parseMulDiv()); }
			else { break; }
		}
		return lhs;
	}

	ExprPtr parseMulDiv()
	{
		ExprPtr lhs = parsePow();
		while (true)
		{
			if (match("*")) { lhs = std::make_unique<BinaryNode>(BinaryNode::Op::Mul, std::move(lhs), parsePow()); }
			else if (match("/")) { lhs = std::make_unique<BinaryNode>(BinaryNode::Op::Div, std::move(lhs), parsePow()); }
			else if (match("%")) { lhs = std::make_unique<BinaryNode>(BinaryNode::Op::Mod, std::move(lhs), parsePow()); }
			else { break; }
		}
		return lhs;
	}

	ExprPtr parsePow()
	{
		ExprPtr lhs = parseUnary();
		if (match("^"))
		{
			return std::make_unique<BinaryNode>(BinaryNode::Op::Pow, std::move(lhs), parsePow());
		}
		return lhs;
	}

	ExprPtr parseUnary()
	{
		if (match("-")) { return std::make_unique<UnaryNode>('-', parseUnary()); }
		if (match("+")) { return parseUnary(); }
		if (match("!")) { return std::make_unique<UnaryNode>('!', parseUnary()); }
		if (match("~")) { return std::make_unique<UnaryNode>('~', parseUnary()); }
		return parsePrimary();
	}

	ExprPtr parsePrimary()
	{
		skipWs();
		if (m_pos >= m_src.size())
		{
			m_error = QStringLiteral("Unexpected end of expression");
			return std::make_unique<ConstNode>(0.0);
		}

		if (match("("))
		{
			ExprPtr inner = parseTernary();
			if (!match(")")) { m_error = QStringLiteral("Missing closing ')'"); }
			return inner;
		}

		// Number literal
		if (std::isdigit(static_cast<unsigned char>(m_src[m_pos])) || m_src[m_pos] == '.')
		{
			const std::size_t start = m_pos;
			while (m_pos < m_src.size()
				&& (std::isdigit(static_cast<unsigned char>(m_src[m_pos])) || m_src[m_pos] == '.'
					|| m_src[m_pos] == 'e' || m_src[m_pos] == 'E'
					|| ((m_src[m_pos] == '+' || m_src[m_pos] == '-') && m_pos > start
						&& (m_src[m_pos - 1] == 'e' || m_src[m_pos - 1] == 'E'))))
			{
				++m_pos;
			}
			const double v = std::stod(m_src.substr(start, m_pos - start));
			return std::make_unique<ConstNode>(v);
		}

		// Identifier or function call
		if (std::isalpha(static_cast<unsigned char>(m_src[m_pos])) || m_src[m_pos] == '_')
		{
			const std::size_t start = m_pos;
			while (m_pos < m_src.size()
				&& (std::isalnum(static_cast<unsigned char>(m_src[m_pos])) || m_src[m_pos] == '_'))
			{
				++m_pos;
			}
			const std::string ident = m_src.substr(start, m_pos - start);
			if (match("("))
			{
				std::vector<ExprPtr> args;
				if (!match(")"))
				{
					do
					{
						args.push_back(parseTernary());
					} while (match(","));
					if (!match(")")) { m_error = QStringLiteral("Missing ')' after function arguments"); }
				}
				return std::make_unique<CallNode>(ident, std::move(args));
			}

			if (ident == "t") { return std::make_unique<VarNode>(VarNode::Kind::T); }
			if (ident == "i") { return std::make_unique<VarNode>(VarNode::Kind::I); }
			if (ident == "sr") { return std::make_unique<VarNode>(VarNode::Kind::SR); }
			if (ident == "dur") { return std::make_unique<VarNode>(VarNode::Kind::Dur); }
			if (ident == "f") { return std::make_unique<VarNode>(VarNode::Kind::F); }
			if (ident == "pi") { return std::make_unique<ConstNode>(std::numbers::pi); }
			if (ident == "tau") { return std::make_unique<ConstNode>(2.0 * std::numbers::pi); }

			m_error = QStringLiteral("Unknown identifier '%1'").arg(QString::fromUtf8(ident.c_str()));
			return std::make_unique<ConstNode>(0.0);
		}

		m_error = QStringLiteral("Unexpected character '%1' at position %2")
			.arg(QChar::fromLatin1(m_src[m_pos]))
			.arg(m_pos + 1);
		return std::make_unique<ConstNode>(0.0);
	}

	std::string m_src;
	std::size_t m_pos = 0;
	QString m_error;
};

} // namespace

ProceduralSynthResult ProceduralSynth::renderToWav(const ProceduralSynthOptions& options, const QString& outputPath)
{
	ProceduralSynthResult res;
	res.outputFile = outputPath;
	res.sampleRate = std::clamp(options.sampleRate, 8000, 192000);

	if (options.expression.trimmed().isEmpty())
	{
		res.error = QStringLiteral("Empty synthesis expression");
		return res;
	}
	if (options.durationSec <= 0.0 || options.durationSec > 120.0)
	{
		res.error = QStringLiteral("Duration must be between 0 and 120 seconds");
		return res;
	}

	QString errL;
	ExprParser parserL(options.expression.toUtf8().toStdString());
	ExprPtr astL = parserL.parse(errL);
	if (!astL || !errL.isEmpty())
	{
		res.error = QStringLiteral("Expression error: ") + errL;
		return res;
	}

	ExprPtr astR;
	if (!options.rightExpression.trimmed().isEmpty())
	{
		QString errR;
		ExprParser parserR(options.rightExpression.toUtf8().toStdString());
		astR = parserR.parse(errR);
		if (!astR || !errR.isEmpty())
		{
			res.error = QStringLiteral("Right channel expression error: ") + errR;
			return res;
		}
	}

	const int totalFrames = std::max(1, static_cast<int>(std::llround(options.durationSec * res.sampleRate)));
	const int loopFrames = (options.fadeLoopSec > 0.0)
		? std::clamp(static_cast<int>(std::llround(options.fadeLoopSec * res.sampleRate)), 1, totalFrames / 2)
		: 0;
	const int renderFrames = totalFrames + loopFrames;
	std::vector<float> interleaved(static_cast<std::size_t>(renderFrames) * 2, 0.0f);

	EvalContext ctxL;
	ctxL.sr = static_cast<double>(res.sampleRate);
	ctxL.dur = options.durationSec;
	ctxL.f = options.baseFreqHz;
	ctxL.rngState = options.seed ? options.seed : 1337u;

	EvalContext ctxR = ctxL;
	ctxR.rngState = ctxL.rngState ^ 0x9E3779B9u;

	auto convertSample = [&](double v) -> float
	{
		if (!std::isfinite(v)) { return 0.0f; }
		if (options.bytebeatMode)
		{
			const int b = static_cast<int>(static_cast<int64_t>(v) & 0xFF);
			return static_cast<float>((static_cast<double>(b) / 127.5) - 1.0);
		}
		return static_cast<float>(v);
	};

	for (int n = 0; n < renderFrames; ++n)
	{
		const double sec = static_cast<double>(n) / static_cast<double>(res.sampleRate);
		ctxL.t = sec;
		ctxL.i = static_cast<double>(n);
		const float l = convertSample(astL->eval(ctxL));

		float r = l;
		if (astR)
		{
			ctxR.t = sec;
			ctxR.i = static_cast<double>(n);
			r = convertSample(astR->eval(ctxR));
		}

		interleaved[static_cast<std::size_t>(n) * 2] = l;
		interleaved[static_cast<std::size_t>(n) * 2 + 1] = r;
	}

	// Optional post-process stereo 2-pole Butterworth high-pass / low-pass
	auto applyStereoSvf = [&](double cutoffHz, bool isHighpass)
	{
		if (cutoffHz <= 0.0) { return; }
		const double fc = std::clamp(cutoffHz, 10.0, res.sampleRate * 0.45);
		const double g = std::tan(std::numbers::pi * fc / static_cast<double>(res.sampleRate));
		const double k = std::numbers::sqrt2; // Butterworth Q = 0.7071 -> k = 1/Q = sqrt(2)
		const double a1 = 1.0 / (1.0 + g * (g + k));
		const double a2 = g * a1;
		const double a3 = g * a2;
		double ic1[2] = {0.0, 0.0};
		double ic2[2] = {0.0, 0.0};
		for (int n = 0; n < renderFrames; ++n)
		{
			for (int ch = 0; ch < 2; ++ch)
			{
				const std::size_t idx = static_cast<std::size_t>(n) * 2 + ch;
				const double v0 = interleaved[idx];
				const double v3 = v0 - ic2[ch];
				const double v1 = a1 * ic1[ch] + a2 * v3;
				const double v2 = ic2[ch] + a2 * ic1[ch] + a3 * v3;
				ic1[ch] = 2.0 * v1 - ic1[ch];
				ic2[ch] = 2.0 * v2 - ic2[ch];
				interleaved[idx] = static_cast<float>(isHighpass ? (v0 - k * v1 - v2) : v2);
			}
		}
	};
	applyStereoSvf(options.highpassHz, true);
	applyStereoSvf(options.lowpassHz, false);

	// Optional seamless crossfade loop: fold tail [totalFrames .. totalFrames+loopFrames) into head [0 .. loopFrames)
	if (loopFrames > 0)
	{
		for (int n = 0; n < loopFrames; ++n)
		{
			const float u = static_cast<float>(n) / static_cast<float>(loopFrames);
			const float wHead = 0.5f * (1.0f - std::cos(std::numbers::pi_v<float> * u));
			const float wTail = 1.0f - wHead;
			for (int ch = 0; ch < 2; ++ch)
			{
				const std::size_t headIdx = static_cast<std::size_t>(n) * 2 + ch;
				const std::size_t tailIdx = static_cast<std::size_t>(totalFrames + n) * 2 + ch;
				interleaved[headIdx] = interleaved[headIdx] * wHead + interleaved[tailIdx] * wTail;
			}
		}
		interleaved.resize(static_cast<std::size_t>(totalFrames) * 2);
	}

	// Optional fade-in and fade-out
	if (options.fadeInSec > 0.0)
	{
		const int fiFrames = std::clamp(static_cast<int>(std::llround(options.fadeInSec * res.sampleRate)), 1, totalFrames);
		for (int n = 0; n < fiFrames; ++n)
		{
			const float gain = 0.5f * (1.0f - std::cos(std::numbers::pi_v<float> * n / fiFrames));
			interleaved[static_cast<std::size_t>(n) * 2] *= gain;
			interleaved[static_cast<std::size_t>(n) * 2 + 1] *= gain;
		}
	}
	if (options.fadeOutSec > 0.0)
	{
		const int foFrames = std::clamp(static_cast<int>(std::llround(options.fadeOutSec * res.sampleRate)), 1, totalFrames);
		for (int n = 0; n < foFrames; ++n)
		{
			const int frame = totalFrames - foFrames + n;
			const float gain = 0.5f * (1.0f + std::cos(std::numbers::pi_v<float> * n / foFrames));
			interleaved[static_cast<std::size_t>(frame) * 2] *= gain;
			interleaved[static_cast<std::size_t>(frame) * 2 + 1] *= gain;
		}
	}

	float peak = 0.0f;
	for (float s : interleaved) { peak = std::max(peak, std::fabs(s)); }

	if (options.normalize && peak > 1e-6f)
	{
		const float gain = 0.95f / peak;
		for (float& s : interleaved) { s *= gain; }
		peak = 0.95f;
	}
	else
	{
		for (float& s : interleaved) { s = std::clamp(s, -1.0f, 1.0f); }
		peak = std::min(peak, 1.0f);
	}

	QDir().mkpath(QFileInfo(outputPath).absolutePath());
	SF_INFO sfinfo{};
	sfinfo.samplerate = res.sampleRate;
	sfinfo.channels = 2;
	sfinfo.format = SF_FORMAT_WAV | SF_FORMAT_PCM_16;

	SNDFILE* sf = sf_open(outputPath.toUtf8().constData(), SFM_WRITE, &sfinfo);
	if (!sf)
	{
		res.error = QStringLiteral("Failed to write WAV file: ") + outputPath;
		return res;
	}

	sf_writef_float(sf, interleaved.data(), totalFrames);
	sf_close(sf);

	res.ok = true;
	res.framesRendered = totalFrames;
	res.peakAmplitude = peak;
	return res;
}

} // namespace lmms
