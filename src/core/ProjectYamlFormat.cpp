/*
 * ProjectYamlFormat.cpp - 2-stage granular YAML project compiler, writer & preset manager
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

#include "ProjectYamlFormat.h"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <functional>
#include <map>
#include <set>
#include <sstream>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QSaveFile>
#include <QStandardPaths>
#include <QTextStream>

#include <yaml-cpp/yaml.h>

#include "ConfigManager.h"
#include "ProjectVersion.h"
#include "lmmsversion.h"

namespace lmms
{

namespace
{

constexpr int BlobThresholdChars = 256;

void addDiagnostic(std::vector<YamlDiagnostic>& diags, YamlDiagnostic::Severity sev,
	const QString& file, int line, int col, const QString& msg)
{
	diags.push_back(YamlDiagnostic{sev, file, line, col, msg});
}

void addNodeError(std::vector<YamlDiagnostic>& diags, const QString& file, const YAML::Node& node, const QString& msg)
{
	const auto mark = node.Mark();
	addDiagnostic(diags, YamlDiagnostic::Severity::Error, file,
		mark.line >= 0 ? mark.line + 1 : 0,
		mark.column >= 0 ? mark.column + 1 : 0,
		msg);
}

void addNodeWarning(std::vector<YamlDiagnostic>& diags, const QString& file, const YAML::Node& node, const QString& msg)
{
	const auto mark = node.Mark();
	addDiagnostic(diags, YamlDiagnostic::Severity::Warning, file,
		mark.line >= 0 ? mark.line + 1 : 0,
		mark.column >= 0 ? mark.column + 1 : 0,
		msg);
}

QString qstr(const std::string& s)
{
	return QString::fromUtf8(s.data(), static_cast<int>(s.size()));
}

std::string u8str(const QString& s)
{
	const QByteArray b = s.toUtf8();
	return std::string(b.constData(), static_cast<std::size_t>(b.size()));
}

QString nodeToQString(const YAML::Node& n, const QString& fallback = QString())
{
	if (!n || !n.IsDefined() || n.IsNull()) { return fallback; }
	try
	{
		return qstr(n.as<std::string>());
	}
	catch (...)
	{
		return fallback;
	}
}

bool writeTextFileAtomic(const QString& path, const QString& content, QString* errorOut = nullptr)
{
	QFileInfo fi(path);
	QDir().mkpath(fi.absolutePath());
	QSaveFile file(path);
	if (!file.open(QIODevice::WriteOnly | QIODevice::Text))
	{
		if (errorOut) { *errorOut = QStringLiteral("Failed to open file for writing: ") + path; }
		return false;
	}
	file.write(content.toUtf8());
	if (!file.commit())
	{
		if (errorOut) { *errorOut = QStringLiteral("Failed to commit file: ") + path; }
		return false;
	}
	return true;
}

QString emitYaml(const YAML::Node& node)
{
	YAML::Emitter out;
	out.SetIndent(2);
	out << node;
	return qstr(out.c_str()) + QLatin1Char('\n');
}

QJsonValue yamlToJsonValue(const YAML::Node& node)
{
	if (!node || !node.IsDefined() || node.IsNull()) { return QJsonValue::Null; }
	if (node.IsScalar())
	{
		const std::string raw = node.Scalar();
		if (node.Tag() != "!")
		{
			if (raw == "true" || raw == "True") { return QJsonValue(true); }
			if (raw == "false" || raw == "False") { return QJsonValue(false); }
			bool okInt = false;
			const qint64 iv = qstr(raw).toLongLong(&okInt);
			if (okInt) { return QJsonValue(iv); }
			bool okDbl = false;
			const double dv = qstr(raw).toDouble(&okDbl);
			if (okDbl) { return QJsonValue(dv); }
		}
		return QJsonValue(qstr(raw));
	}
	if (node.IsSequence())
	{
		QJsonArray arr;
		for (const auto& item : node) { arr.append(yamlToJsonValue(item)); }
		return arr;
	}
	if (node.IsMap())
	{
		QJsonObject obj;
		for (const auto& kv : node)
		{
			obj.insert(nodeToQString(kv.first), yamlToJsonValue(kv.second));
		}
		return obj;
	}
	return QJsonValue::Null;
}

YAML::Node scalarFromAttr(const QString& val)
{
	bool okInt = false;
	const qlonglong iv = val.toLongLong(&okInt);
	if (okInt) { return YAML::Node(static_cast<long long>(iv)); }
	bool okDbl = false;
	const double dv = val.toDouble(&okDbl);
	if (okDbl && !val.isEmpty() && !val.startsWith(QLatin1Char('0')) && val != QStringLiteral("inf")
		&& val != QStringLiteral("nan"))
	{
		return YAML::Node(dv);
	}
	return YAML::Node(u8str(val));
}

QString trackTypeToString(int typeCode)
{
	switch (typeCode)
	{
	case 0: return QStringLiteral("instrument");
	case 1: return QStringLiteral("pattern");
	case 2: return QStringLiteral("sample");
	case 5: return QStringLiteral("automation");
	default: return QStringLiteral("instrument");
	}
}

int trackTypeFromString(const QString& typeStr)
{
	const QString t = typeStr.trimmed().toLower();
	if (t == QStringLiteral("instrument") || t == QStringLiteral("0")) { return 0; }
	if (t == QStringLiteral("pattern") || t == QStringLiteral("bb") || t == QStringLiteral("1")) { return 1; }
	if (t == QStringLiteral("sample") || t == QStringLiteral("2")) { return 2; }
	if (t == QStringLiteral("automation") || t == QStringLiteral("5")) { return 5; }
	return -1;
}

//! Check if a child element is a plain non-automated logarithmic AutomatableModel wrapper
//! (e.g., <threshold id="123" value="-16" scale_type="log"/>) that can be represented cleanly as a flat YAML attr.
bool isFlattenableLogModelChild(const QDomElement& child, const std::set<QString>* automatedIds)
{
	if (!child.firstChildElement().isNull() || !child.text().trimmed().isEmpty()) { return false; }
	if (!child.hasAttribute(QStringLiteral("value"))) { return false; }
	if (child.attribute(QStringLiteral("scale_type")) != QStringLiteral("log")) { return false; }
	if (child.hasAttribute(QStringLiteral("nodename")) || child.tagName() == QStringLiteral("automatablemodel"))
	{
		return false;
	}
	if (automatedIds && child.hasAttribute(QStringLiteral("id"))
		&& automatedIds->count(child.attribute(QStringLiteral("id"))) > 0)
	{
		return false;
	}
	const auto attrs = child.attributes();
	for (int i = 0; i < attrs.count(); ++i)
	{
		const QString an = attrs.item(i).nodeName();
		if (an != QStringLiteral("id") && an != QStringLiteral("value") && an != QStringLiteral("scale_type"))
		{
			return false;
		}
	}
	return true;
}

//! Convert generic XML element (e.g., plugin settings, FX effect, eldata) to compact YAML, extracting large blobs
YAML::Node xmlElementToYaml(const QDomElement& elem, const QString& projectDir, const QString& blobPrefix,
	int& blobCounter, const std::set<QString>* automatedIds = nullptr)
{
	YAML::Node node(YAML::NodeType::Map);

	// Attributes sorted deterministically (including flattened non-automated logarithmic child models)
	std::map<QString, QString> mergedAttrs;
	const auto attrs = elem.attributes();
	for (int i = 0; i < attrs.count(); ++i)
	{
		const QString name = attrs.item(i).nodeName();
		mergedAttrs[name] = elem.attribute(name);
	}

	// Child elements
	YAML::Node children(YAML::NodeType::Sequence);
	for (QDomElement child = elem.firstChildElement(); !child.isNull(); child = child.nextSiblingElement())
	{
		if (isFlattenableLogModelChild(child, automatedIds) && mergedAttrs.count(child.tagName()) == 0)
		{
			mergedAttrs[child.tagName()] = child.attribute(QStringLiteral("value"));
			continue;
		}

		// Extract huge opaque XML subtrees (like ZynAddSubFX-data) into blobs/*.xml
		if (child.tagName() == QStringLiteral("ZynAddSubFX-data"))
		{
			QString xmlBuf;
			QTextStream ts(&xmlBuf);
			child.save(ts, 2);
			const QString relBlob = QStringLiteral("blobs/%1_zyn_%2.xml").arg(blobPrefix).arg(++blobCounter);
			writeTextFileAtomic(QDir(projectDir).filePath(relBlob), xmlBuf);
			YAML::Node childObj(YAML::NodeType::Map);
			childObj["tag"] = u8str(child.tagName());
			childObj["xml_blob"] = u8str(relBlob);
			children.push_back(childObj);
			continue;
		}

		YAML::Node childObj = xmlElementToYaml(child, projectDir, blobPrefix, blobCounter, automatedIds);
		childObj["tag"] = u8str(child.tagName());
		children.push_back(childObj);
	}

	YAML::Node attrNode(YAML::NodeType::Map);
	for (const auto& [name, val] : mergedAttrs)
	{
		if (val.size() > BlobThresholdChars)
		{
			const QString relBlob = QStringLiteral("blobs/%1_%2_%3.blob")
				.arg(blobPrefix, MusicalNotation::slugify(name, QStringLiteral("data")))
				.arg(++blobCounter);
			writeTextFileAtomic(QDir(projectDir).filePath(relBlob), val);
			YAML::Node blobRef(YAML::NodeType::Map);
			blobRef["blob"] = u8str(relBlob);
			attrNode[u8str(name)] = blobRef;
		}
		else
		{
			attrNode[u8str(name)] = scalarFromAttr(val);
		}
	}
	if (attrNode.size() > 0)
	{
		node["attrs"] = attrNode;
	}
	if (children.size() > 0)
	{
		node["children"] = children;
	}

	const QString text = elem.text().trimmed();
	if (!text.isEmpty() && elem.firstChildElement().isNull())
	{
		node["text"] = u8str(text);
	}

	return node;
}

//! Restore generic YAML representation back into a QDomElement
void yamlToXmlElement(const YAML::Node& node, const QString& projectRoot, const QString& filePath,
	QDomDocument& doc, QDomElement& targetElem, std::vector<YamlDiagnostic>& diagnostics)
{
	if (!node || !node.IsMap()) { return; }

	if (const YAML::Node attrs = node["attrs"]; attrs && attrs.IsMap())
	{
		for (const auto& kv : attrs)
		{
			const QString key = nodeToQString(kv.first);
			const YAML::Node valNode = kv.second;
			if (valNode.IsMap() && valNode["blob"])
			{
				const QString relBlob = nodeToQString(valNode["blob"]);
				const QString fullPath = QDir(projectRoot).filePath(relBlob);
				QFile bf(fullPath);
				if (!bf.open(QIODevice::ReadOnly))
				{
					addNodeError(diagnostics, filePath, valNode,
						QStringLiteral("Missing blob file: ") + relBlob);
					continue;
				}
				targetElem.setAttribute(key, QString::fromUtf8(bf.readAll()));
			}
			else
			{
				targetElem.setAttribute(key, nodeToQString(valNode));
			}
		}
	}

	if (const YAML::Node textNode = node["text"]; textNode && textNode.IsScalar())
	{
		targetElem.appendChild(doc.createTextNode(nodeToQString(textNode)));
	}

	if (const YAML::Node children = node["children"]; children && children.IsSequence())
	{
		for (const auto& childNode : children)
		{
			if (!childNode.IsMap() || !childNode["tag"]) { continue; }
			const QString tag = nodeToQString(childNode["tag"]);

			if (childNode["xml_blob"])
			{
				const QString relBlob = nodeToQString(childNode["xml_blob"]);
				const QString fullPath = QDir(projectRoot).filePath(relBlob);
				QFile bf(fullPath);
				if (!bf.open(QIODevice::ReadOnly))
				{
					addNodeError(diagnostics, filePath, childNode,
						QStringLiteral("Missing XML blob file: ") + relBlob);
					continue;
				}
				QDomDocument subDoc;
				QString parseErr;
				if (!subDoc.setContent(bf.readAll(), &parseErr))
				{
					addNodeError(diagnostics, filePath, childNode,
						QStringLiteral("Invalid XML blob '%1': %2").arg(relBlob, parseErr));
					continue;
				}
				targetElem.appendChild(doc.importNode(subDoc.documentElement(), true));
				continue;
			}

			QDomElement childElem = doc.createElement(tag);
			yamlToXmlElement(childNode, projectRoot, filePath, doc, childElem, diagnostics);
			targetElem.appendChild(childElem);
		}
	}
}

//! Serialize an <fxchain> element into a readable YAML list of effects
YAML::Node fxChainToYaml(const QDomElement& fxChainElem, const QString& projectDir, const QString& blobPrefix,
	int& blobCounter, const std::set<QString>* automatedIds = nullptr)
{
	YAML::Node fxNode(YAML::NodeType::Map);
	fxNode["enabled"] = (fxChainElem.attribute(QStringLiteral("enabled"), QStringLiteral("0")) == QStringLiteral("1"));
	YAML::Node effects(YAML::NodeType::Sequence);
	for (QDomElement eff = fxChainElem.firstChildElement(QStringLiteral("effect"));
		!eff.isNull();
		eff = eff.nextSiblingElement(QStringLiteral("effect")))
	{
		YAML::Node eNode(YAML::NodeType::Map);
		eNode["name"] = u8str(eff.attribute(QStringLiteral("name")));
		eNode["on"] = (eff.attribute(QStringLiteral("on"), QStringLiteral("1")) == QStringLiteral("1"));
		eNode["wet"] = eff.attribute(QStringLiteral("wet"), QStringLiteral("1")).toDouble();
		if (eff.hasAttribute(QStringLiteral("autoquit")))
		{
			eNode["autoquit"] = (eff.attribute(QStringLiteral("autoquit")) == QStringLiteral("1"));
		}

		// Capture plugin key (for LADSPA/LV2) cleanly
		if (const QDomElement keyElem = eff.firstChildElement(QStringLiteral("key")); !keyElem.isNull())
		{
			YAML::Node keyMap(YAML::NodeType::Map);
			for (QDomElement attr = keyElem.firstChildElement(QStringLiteral("attribute"));
				!attr.isNull();
				attr = attr.nextSiblingElement(QStringLiteral("attribute")))
			{
				keyMap[u8str(attr.attribute(QStringLiteral("name")))] = u8str(attr.attribute(QStringLiteral("value")));
			}
			if (keyMap.size() > 0) { eNode["plugin_key"] = keyMap; }
		}

		// Preserve all plugin control children generically
		YAML::Node controls(YAML::NodeType::Sequence);
		for (QDomElement c = eff.firstChildElement(); !c.isNull(); c = c.nextSiblingElement())
		{
			if (c.tagName() == QStringLiteral("key")) { continue; }
			YAML::Node cYaml = xmlElementToYaml(c, projectDir, blobPrefix + QStringLiteral("_fx"), blobCounter,
				automatedIds);
			cYaml["tag"] = u8str(c.tagName());
			controls.push_back(cYaml);
		}
		if (controls.size() > 0) { eNode["controls"] = controls; }
		effects.push_back(eNode);
	}
	if (effects.size() > 0) { fxNode["effects"] = effects; }
	return fxNode;
}

//! Compile a YAML fx_chain back to an <fxchain> QDomElement
QDomElement yamlToFxChainDom(const YAML::Node& fxNode, const QString& projectRoot, const QString& filePath,
	QDomDocument& doc, std::vector<YamlDiagnostic>& diagnostics)
{
	QDomElement fxElem = doc.createElement(QStringLiteral("fxchain"));
	const bool enabled = fxNode["enabled"] ? fxNode["enabled"].as<bool>(false) : false;
	fxElem.setAttribute(QStringLiteral("enabled"), enabled ? 1 : 0);

	int count = 0;
	if (const YAML::Node effects = fxNode["effects"]; effects && effects.IsSequence())
	{
		for (const auto& eNode : effects)
		{
			if (!eNode.IsMap() || !eNode["name"])
			{
				addNodeError(diagnostics, filePath, eNode, QStringLiteral("Effect entry missing required 'name'"));
				continue;
			}
			QDomElement eff = doc.createElement(QStringLiteral("effect"));
			eff.setAttribute(QStringLiteral("name"), nodeToQString(eNode["name"]));
			eff.setAttribute(QStringLiteral("on"), (eNode["on"] ? eNode["on"].as<bool>(true) : true) ? 1 : 0);
			eff.setAttribute(QStringLiteral("wet"), eNode["wet"] ? eNode["wet"].as<double>(1.0) : 1.0);
			eff.setAttribute(QStringLiteral("autoquit"),
				(eNode["autoquit"] ? eNode["autoquit"].as<bool>(true) : true) ? 1 : 0);
			eff.setAttribute(QStringLiteral("autoquit_numerator"), 4);
			eff.setAttribute(QStringLiteral("autoquit_denominator"), 4);
			eff.setAttribute(QStringLiteral("syncmode"), 0);

			if (const YAML::Node controls = eNode["controls"]; controls && controls.IsSequence())
			{
				for (const auto& cNode : controls)
				{
					if (!cNode.IsMap() || !cNode["tag"]) { continue; }
					QDomElement cElem = doc.createElement(nodeToQString(cNode["tag"]));
					yamlToXmlElement(cNode, projectRoot, filePath, doc, cElem, diagnostics);
					eff.appendChild(cElem);
				}
			}

			if (const YAML::Node keyMap = eNode["plugin_key"]; keyMap && keyMap.IsMap())
			{
				QDomElement keyElem = doc.createElement(QStringLiteral("key"));
				for (const auto& kv : keyMap)
				{
					QDomElement a = doc.createElement(QStringLiteral("attribute"));
					a.setAttribute(QStringLiteral("name"), nodeToQString(kv.first));
					a.setAttribute(QStringLiteral("value"), nodeToQString(kv.second));
					keyElem.appendChild(a);
				}
				eff.appendChild(keyElem);
			}

			fxElem.appendChild(eff);
			++count;
		}
	}

	fxElem.setAttribute(QStringLiteral("numofeffects"), count);
	return fxElem;
}

//! Check whether an <eldata> element is completely untouched default values
bool isDefaultEldata(const QDomElement& eldata)
{
	if (eldata.attribute(QStringLiteral("fwet"), QStringLiteral("0")).toDouble() != 0.0) { return false; }
	for (const char* childName : {"elvol", "elcut", "elres"})
	{
		const QDomElement c = eldata.firstChildElement(QString::fromLatin1(childName));
		if (c.isNull()) { continue; }
		if (c.attribute(QStringLiteral("amt"), QStringLiteral("0")).toDouble() != 0.0) { return false; }
		if (c.attribute(QStringLiteral("lamt"), QStringLiteral("0")).toDouble() != 0.0) { return false; }
		if (c.attribute(QStringLiteral("ctlenvamt"), QStringLiteral("0")).toDouble() != 0.0) { return false; }
	}
	return true;
}

//! Build a map of numeric jo_id_t -> semantic path across an LMMS DataFile DOM
void collectSemanticIds(const QDomElement& elem, const QString& prefix, std::map<QString, QString>& idToSemantic)
{
	if (elem.hasAttribute(QStringLiteral("id")))
	{
		const QString id = elem.attribute(QStringLiteral("id"));
		if (!id.isEmpty() && id != QStringLiteral("0"))
		{
			idToSemantic[id] = prefix;
		}
	}

	std::map<QString, int> tagCounters;
	for (QDomElement child = elem.firstChildElement(); !child.isNull(); child = child.nextSiblingElement())
	{
		const QString tag = child.tagName();
		const int idx = tagCounters[tag]++;
		QString seg = tag;
		if (child.hasAttribute(QStringLiteral("name")) && !child.attribute(QStringLiteral("name")).isEmpty())
		{
			seg = MusicalNotation::slugify(child.attribute(QStringLiteral("name")), tag);
		}
		else if (idx > 0)
		{
			seg = QStringLiteral("%1[%2]").arg(tag).arg(idx);
		}
		const QString childPrefix = prefix.isEmpty() ? seg : (prefix + QLatin1Char('/') + seg);
		collectSemanticIds(child, childPrefix, idToSemantic);
	}
}

QString resolveSamplePath(const QString& projectRoot, const QString& src, bool* usedBareProjectFallback = nullptr)
{
	if (usedBareProjectFallback) { *usedBareProjectFallback = false; }
	if (src.isEmpty()) { return QString(); }

	const QFileInfo direct(src);
	if (direct.isAbsolute() && direct.exists()) { return direct.absoluteFilePath(); }

	const QString inProj = QDir(projectRoot).filePath(src);
	if (QFileInfo::exists(inProj)) { return QFileInfo(inProj).absoluteFilePath(); }

	if (!src.startsWith(QStringLiteral("samples/")))
	{
		const QString inProjSamples = QDir(projectRoot).filePath(QStringLiteral("samples/") + src);
		if (QFileInfo::exists(inProjSamples))
		{
			if (usedBareProjectFallback) { *usedBareProjectFallback = true; }
			return QFileInfo(inProjSamples).absoluteFilePath();
		}
	}

	const QString inGlobal = QDir(ProjectYamlFormat::globalSamplesDir()).filePath(src);
	if (QFileInfo::exists(inGlobal)) { return QFileInfo(inGlobal).absoluteFilePath(); }

	if (ConfigManager::inst())
	{
		const QString inUser = QDir(ConfigManager::inst()->userSamplesDir()).filePath(src);
		if (QFileInfo::exists(inUser)) { return QFileInfo(inUser).absoluteFilePath(); }

		const QString inFactory = QDir(ConfigManager::inst()->factorySamplesDir()).filePath(src);
		if (QFileInfo::exists(inFactory)) { return QFileInfo(inFactory).absoluteFilePath(); }
	}
	return QString();
}

uint32_t nextGrooveRand(uint32_t& state)
{
	uint32_t x = state ? state : 0x9E3779B9u;
	x ^= x << 13;
	x ^= x >> 17;
	x ^= x << 5;
	state = x;
	return x;
}

double grooveRandSigned(uint32_t& state)
{
	return (static_cast<double>(nextGrooveRand(state)) / 2147483647.5) - 1.0;
}

tick_t applySwingToTick(tick_t pos, double swing, tick_t gridTicks)
{
	if (swing <= 0.5001 || gridTicks <= 0) { return pos; }
	const tick_t pairTicks = gridTicks * 2;
	const tick_t rem = pos % pairTicks;
	// Match offbeat notes within +-2 ticks of the half-pair grid point
	if (std::abs(rem - gridTicks) <= 2)
	{
		const double clampedSwing = std::clamp(swing, 0.5, 0.75);
		const tick_t shift = static_cast<tick_t>(std::llround((clampedSwing - 0.5) * static_cast<double>(pairTicks)));
		return std::max<tick_t>(0, pos + shift);
	}
	return pos;
}

QString resolvePresetPath(const QString& projectRoot, const QString& presetRef)
{
	const QFileInfo direct(presetRef);
	if (direct.isAbsolute() && direct.exists()) { return direct.absoluteFilePath(); }

	const QString inProject = QDir(projectRoot).filePath(presetRef);
	if (QFileInfo::exists(inProject)) { return inProject; }

	const QString inProjectPresets = QDir(projectRoot).filePath(QStringLiteral("presets/") + presetRef);
	if (QFileInfo::exists(inProjectPresets)) { return inProjectPresets; }

	const QString inGlobal = QDir(ProjectYamlFormat::globalPresetsDir()).filePath(presetRef);
	if (QFileInfo::exists(inGlobal)) { return inGlobal; }

	if (!presetRef.endsWith(QStringLiteral(".preset.yaml")))
	{
		return resolvePresetPath(projectRoot, presetRef + QStringLiteral(".preset.yaml"));
	}
	return QString();
}

YAML::Node loadYamlSafe(const QString& filePath, std::vector<YamlDiagnostic>& diagnostics)
{
	try
	{
		return YAML::LoadFile(u8str(filePath));
	}
	catch (const YAML::ParserException& ex)
	{
		addDiagnostic(diagnostics, YamlDiagnostic::Severity::Error, filePath,
			ex.mark.line >= 0 ? ex.mark.line + 1 : 0,
			ex.mark.column >= 0 ? ex.mark.column + 1 : 0,
			QStringLiteral("YAML syntax error: ") + qstr(ex.msg));
	}
	catch (const YAML::Exception& ex)
	{
		addDiagnostic(diagnostics, YamlDiagnostic::Severity::Error, filePath, 0, 0,
			QStringLiteral("Failed to read YAML: ") + qstr(ex.msg));
	}
	return YAML::Node();
}

//! Write a single clip DOM element (<midiclip>, <pattern>, <automationclip>, <sampleclip>, <patternclip>) to YAML
YAML::Node clipDomToYaml(const QDomElement& clipElem, const TimeSig& sig,
	const std::map<QString, QString>& idToSemantic)
{
	YAML::Node node(YAML::NodeType::Map);
	const QString tag = clipElem.tagName();
	const QString name = clipElem.attribute(QStringLiteral("name"));
	if (!name.isEmpty()) { node["name"] = u8str(name); }

	const tick_t pos = clipElem.attribute(QStringLiteral("pos"), QStringLiteral("0")).toInt();
	const tick_t len = clipElem.attribute(QStringLiteral("len"), QStringLiteral("192")).toInt();
	node["position"] = u8str(MusicalNotation::formatPosition(pos, sig));
	if (len > 0) { node["length"] = u8str(MusicalNotation::formatDuration(len, sig)); }

	const bool muted = (clipElem.attribute(QStringLiteral("muted"), QStringLiteral("0")) == QStringLiteral("1"))
		|| (clipElem.attribute(QStringLiteral("mute"), QStringLiteral("0")) == QStringLiteral("1"));
	if (muted) { node["muted"] = true; }

	if (clipElem.hasAttribute(QStringLiteral("color")))
	{
		node["color"] = u8str(clipElem.attribute(QStringLiteral("color")));
	}

	if (tag == QStringLiteral("midiclip") || tag == QStringLiteral("pattern"))
	{
		node["kind"] = "midi";
		if (clipElem.hasAttribute(QStringLiteral("steps")))
		{
			const int steps = clipElem.attribute(QStringLiteral("steps")).toInt();
			if (steps != 16) { node["steps"] = steps; }
		}
		if (clipElem.hasAttribute(QStringLiteral("type")))
		{
			const int mtype = clipElem.attribute(QStringLiteral("type")).toInt();
			if (mtype == 0) { node["beat_clip"] = true; }
		}

		YAML::Node notes(YAML::NodeType::Sequence);
		for (QDomElement n = clipElem.firstChildElement(QStringLiteral("note"));
			!n.isNull();
			n = n.nextSiblingElement(QStringLiteral("note")))
		{
			YAML::Node nNode(YAML::NodeType::Map);
			const tick_t nPos = n.attribute(QStringLiteral("pos"), QStringLiteral("0")).toInt();
			const tick_t nLen = n.attribute(QStringLiteral("len"), QStringLiteral("12")).toInt();
			const int key = n.attribute(QStringLiteral("key"), QStringLiteral("60")).toInt();
			const int vol = n.attribute(QStringLiteral("vol"), QStringLiteral("100")).toInt();
			const int pan = n.attribute(QStringLiteral("pan"), QStringLiteral("0")).toInt();

			nNode["at"] = u8str(MusicalNotation::formatPosition(nPos, sig));
			nNode["note"] = u8str(MusicalNotation::formatNote(key));
			nNode["len"] = u8str(MusicalNotation::formatDuration(nLen, sig));
			if (vol != 100) { nNode["vel"] = vol; }
			if (pan != 0) { nNode["pan"] = pan; }

			// Per-note detuning / pitch-bend curve
			const QDomElement autoClip = n.firstChildElement(QStringLiteral("automationclip"));
			if (!autoClip.isNull())
			{
				YAML::Node detuneSeq(YAML::NodeType::Sequence);
				for (QDomElement t = autoClip.firstChildElement(QStringLiteral("time"));
					!t.isNull();
					t = t.nextSiblingElement(QStringLiteral("time")))
				{
					YAML::Node pt(YAML::NodeType::Map);
					const tick_t tPos = t.attribute(QStringLiteral("pos"), QStringLiteral("0")).toInt();
					pt["at"] = u8str(MusicalNotation::formatDuration(tPos, sig));
					pt["semitones"] = t.attribute(QStringLiteral("value"), QStringLiteral("0")).toDouble();
					detuneSeq.push_back(pt);
				}
				if (detuneSeq.size() > 0) { nNode["detune"] = detuneSeq; }
			}
			notes.push_back(nNode);
		}
		node["notes"] = notes;
	}
	else if (tag == QStringLiteral("automationclip"))
	{
		node["kind"] = "automation";
		const int prog = clipElem.attribute(QStringLiteral("prog"), QStringLiteral("1")).toInt();
		node["progression"] = (prog == 0 ? "discrete" : (prog == 2 ? "cubic" : "linear"));
		if (clipElem.hasAttribute(QStringLiteral("tens")))
		{
			const double tens = clipElem.attribute(QStringLiteral("tens")).toDouble();
			if (tens != 1.0) { node["tension"] = tens; }
		}

		YAML::Node targets(YAML::NodeType::Sequence);
		for (QDomElement obj = clipElem.firstChildElement(QStringLiteral("object"));
			!obj.isNull();
			obj = obj.nextSiblingElement(QStringLiteral("object")))
		{
			const QString rawId = obj.attribute(QStringLiteral("id"));
			const auto it = idToSemantic.find(rawId);
			targets.push_back(u8str(it != idToSemantic.end() ? it->second : (QStringLiteral("id:") + rawId)));
		}
		if (targets.size() > 0) { node["targets"] = targets; }

		YAML::Node points(YAML::NodeType::Sequence);
		for (QDomElement t = clipElem.firstChildElement(QStringLiteral("time"));
			!t.isNull();
			t = t.nextSiblingElement(QStringLiteral("time")))
		{
			YAML::Node pt(YAML::NodeType::Map);
			const tick_t tPos = t.attribute(QStringLiteral("pos"), QStringLiteral("0")).toInt();
			pt["at"] = u8str(MusicalNotation::formatPosition(tPos, sig));
			pt["value"] = t.attribute(QStringLiteral("value"), QStringLiteral("0")).toDouble();
			if (t.hasAttribute(QStringLiteral("outValue"))
				&& t.attribute(QStringLiteral("outValue")) != t.attribute(QStringLiteral("value")))
			{
				pt["out_value"] = t.attribute(QStringLiteral("outValue")).toDouble();
			}
			points.push_back(pt);
		}
		node["points"] = points;
	}
	else if (tag == QStringLiteral("sampleclip"))
	{
		node["kind"] = "sample";
		node["src"] = u8str(clipElem.attribute(QStringLiteral("src")));
		if (clipElem.hasAttribute(QStringLiteral("off")))
		{
			const tick_t off = clipElem.attribute(QStringLiteral("off")).toInt();
			if (off != 0) { node["offset"] = u8str(MusicalNotation::formatDuration(off, sig)); }
		}
	}
	else if (tag == QStringLiteral("patternclip") || tag == QStringLiteral("bbtco"))
	{
		node["kind"] = "pattern";
	}

	return node;
}

QString defaultSkillMd()
{
	return QStringLiteral(
		"# Codepositor — AI Agent Music Production Skill\n\n"
		"You are working inside a **Codepositor** project directory. Every musical element of the song—tempo, key, mixer routing, instruments, effects, patterns, MIDI clips, per-note detune curves, groove/humanization, and automations—is stored as clean, modular YAML files. The `codepositor` CLI is your compiler, debugger, synthesizer, audio analyzer, and build tool.\n\n"
		"> **Output format**: All `codepositor` inspection and analysis commands output **compact YAML by default** (pass `--json` if you need JSON). Internal logs are suppressed by default (pass `--verbose` to print them to `stderr`).\n\n"
		"---\n\n"
		"## 1. Project Layout\n\n"
		"```text\n"
		"<project-root>/\n"
		"├── project.yaml                # Global BPM, time_signature, optional key, master_volume, tracks order\n"
		"├── mixer/\n"
		"│   └── 00_master.yaml          # Mixer channels (index, volume, sends, fx_chain)\n"
		"├── tracks/\n"
		"│   └── <slug>/\n"
		"│       ├── track.yaml          # Instrument (or preset ref), params, eldata, fx_chain, mixer_channel\n"
		"│       └── clips/\n"
		"│           └── <clip>.yaml     # MIDI notes (with optional detune/swing/humanize), automation points, or sample refs\n"
		"├── presets/                    # Project-local reusable presets (*.preset.yaml)\n"
		"├── samples/                    # Project-local audio assets (.wav, .ogg, .flac)\n"
		"├── blobs/                      # Opaque plugin binary chunks / large XML subtrees\n"
		"└── .codepositor-ui.yaml        # GUI window geometry (gitignored)\n"
		"```\n\n"
		"---\n\n"
		"## 2. Standard Agent Composition Loop\n\n"
		"1. **Inspect the project & YAML schemas**:\n"
		"   ```bash\n"
		"   codepositor inspect .\n"
		"   codepositor schema                  # Concise YAML reference for project/track/clip/mixer/fx/preset\n"
		"   ```\n"
		"2. **Discover sounds & plugins before guessing names**:\n"
		"   ```bash\n"
		"   codepositor search-assets --kind sample --category drums --query kick --sub-min 0.5 --decay-max 300\n"
		"   codepositor search-assets --kind preset --query bass\n"
		"   codepositor list-instruments\n"
		"   codepositor list-effects\n"
		"   codepositor describe-plugin tripleoscillator --yaml-snippet\n"
		"   codepositor describe-plugin reverbsc --yaml-snippet\n"
		"   ```\n"
		"3. **Verify exact music theory & voice-leading**:\n"
		"   ```bash\n"
		"   codepositor theory scale \"D dorian\" --octave 2-5\n"
		"   codepositor theory chord \"A7b9\" --octave 3\n"
		"   codepositor theory progression \"Dm9 G13 Cmaj9 A7b9\" --voice-lead --range C3-G4\n"
		"   ```\n"
		"4. **Edit YAML files directly**:\n"
		"   - Positions use 1-based `bar:beat` (`\"1:1\"`, `\"1:1.5\"`, `\"2:3\"`), bars (`\"4b\"`), fractions (`\"1/8\"`, `\"1/8.\"`, `\"1/8t\"`), or raw ticks (`\"96t\"`).\n"
		"   - Pitches use standard note names (`C4`, `F#3`, `Bb5`).\n"
		"   - Optional clip groove: `swing: 0.62`, `humanize_timing_ms: 8`, `humanize_vel: 6`, or bake via `codepositor groove <clip.yaml>`.\n"
		"5. **Validate granularly & strictly**:\n"
		"   ```bash\n"
		"   codepositor validate . --file tracks/01_synth/clips/01_intro.yaml\n"
		"   codepositor validate . --strict     # Verifies sample paths, installed plugins, param names & mixer cycles\n"
		"   ```\n"
		"6. **Build & verify audio**:\n"
		"   ```bash\n"
		"   # Fast partial render (supports --preroll 1b so long sustained notes/tails ring into --bars)\n"
		"   codepositor render . --bars 5-8 --preroll 1b --tracks 01_synth -o /tmp/preview.wav\n"
		"   codepositor analyze /tmp/preview.wav\n"
		"   # Single-command mix + per-track stem metrics table\n"
		"   codepositor mix-report . --bars 5-8\n"
		"   # Full export & clean slug-named stems\n"
		"   codepositor render . -o dist/song.wav\n"
		"   codepositor render . --stems -o dist/stems/\n"
		"   ```\n\n"
		"---\n\n"
		"## 3. YAML Cheat Sheet\n\n"
		"### Track (`tracks/<slug>/track.yaml`)\n"
		"```yaml\n"
		"name: Warm Keys\n"
		"type: instrument\n"
		"instrument: tripleoscillator\n"
		"vol: 70\n"
		"pan: 0\n"
		"base_note: A3        # Use base_note: C4 for audiofileprocessor drums/one-shots!\n"
		"mixer_channel: 1\n"
		"params:\n"
		"  wavetype0: 2       # 0=sine, 1=triangle, 2=saw, 3=square, 4=moogsaw, 5=exp, 6=noise, 7=user\n"
		"  vol0: 55\n"
		"eldata:\n"
		"  attrs:\n"
		"    fwet: 1          # 1 enables the filter! 0 bypasses it\n"
		"    ftype: 0         # 0=LowPass, 1=HiPass, 2=BandPassCSG, 3=BandPassCZPG, 4=Notch, 5=AllPass, 6=Moog, 7=2xLowPass\n"
		"    fcut: 2400       # Hz\n"
		"    fres: 0.7\n"
		"  children:\n"
		"    - tag: elvol\n"
		"      attrs: {amt: 1, att: 0.01, dec: 0.4, sust: 0.6, rel: 0.35}\n"
		"fx_chain:\n"
		"  enabled: true\n"
		"  effects:\n"
		"    - name: reverbsc\n"
		"      on: true\n"
		"      wet: 0.25\n"
		"      controls:\n"
		"        - tag: ReverbSCControls\n"
		"          attrs: {size: 0.78, color: 6500, input_gain: 0, output_gain: 0}\n"
		"```\n\n"
		"### Native Effect Control Tags (use `codepositor describe-plugin <fx> --yaml-snippet`)\n"
		"- `reverbsc` → `ReverbSCControls` | `delay` → `Delay` | `compressor` → `CompressorControls`\n"
		"- `stereoenhancer` → `stereoenhancercontrols` | `eq` → `Eq` | `waveshaper` → `waveshapercontrols`\n"
		"- `bassbooster` → `bassboostercontrols` | `amplifier` → `AmplifierControls`\n\n"
		"### Mixer Channel (`mixer/01_keys.yaml`)\n"
		"```yaml\n"
		"index: 1\n"
		"name: Keys\n"
		"volume: 0.9\n"
		"fx_chain:\n"
		"  enabled: true\n"
		"  effects:\n"
		"    - name: stereoenhancer\n"
		"      on: true\n"
		"      wet: 0.5\n"
		"      controls:\n"
		"        - tag: stereoenhancercontrols\n"
		"          attrs: {width: 45}\n"
		"sends:\n"
		"  - channel: 0\n"
		"    amount: 1.0\n"
		"```\n\n"
		"### Asset Paths\n"
		"- Project-local samples: `src: samples/<file>.wav` (matches `search-assets --scope project`).\n"
		"- Factory samples: `src: drums/<file>.ogg` (e.g., `drums/kick01.ogg`).\n"
		"- For drums/one-shots in `audiofileprocessor`, set `base_note: C4` and trigger on `C4`.\n\n"
		"---\n\n"
		"## 4. Sound Design: `xpressive` vs `synth` & Presets\n\n"
		"- **Real-time formula synth (`xpressive`)**: Parameter keys are **UPPERCASE** (`O1`, `O2`, `PAN1`, `PAN2`, `A1..A3`, `RELTRANS`). Uses phase cycles in `[0,1]` (`sinew(t*f)`):\n"
		"  ```yaml\n"
		"  instrument: xpressive\n"
		"  params:\n"
		"    O1: \"sinew(t*f + 0.35*sinew(2*t*f)) * exp(-2.5*t)\"\n"
		"    O2: \"sinew(t*f*1.003 + 0.35*sinew(2*t*f)) * exp(-2.5*t)\"\n"
		"  ```\n"
		"- **Procedural WAV generator (`synth`)**: Uses radians (`sin(tau*f*t)`) plus `sinew`, `saww`, `squarew`, `trianglew`, `env(att,dec)`, `noise()`, `pink()`, `lp(x,hz,q)`, `hp(x,hz,q)`, `bp(x,hz,q)`, `tanh`, `clamp`, and post-FX flags `--lowpass`, `--highpass`, `--fade-in`, `--fade-out`, `--fade-loop`:\n"
		"  ```bash\n"
		"  codepositor synth \"sin(tau*(140*exp(-22*t)+48)*t)*env(0.002,0.18)\" -o samples/kick.wav --duration 0.45\n"
		"  codepositor synth \"lp(pink(),1200)*0.3\" --expr-r \"lp(pink(),1200)*0.3\" -o samples/vinyl.wav --duration 4.0 --fade-loop 0.25\n"
		"  ```\n"
		"- **Reusable presets**: `codepositor preset save <track-slug> \"My Patch\" [--global]` → reference via `preset: presets/my_patch.preset.yaml`.\n\n"
		"---\n\n"
		"## 5. Audio Engineering & Verification Targets\n\n"
		"- **Headroom**: `clipping_samples: 0`, master `peak_db` between `-1.0` and `-3.0 dB`, `lufs_approx_db` around `-14` to `-20 dB` (genre-dependent).\n"
		"- **Stereo image**: Master `lr_correlation > 0.5`; bass/sub tracks mono (`stereo_width < 0.05`).\n"
		"- **Spectral centroid guide**: Lofi/jazz `900–1600 Hz`; warm indie/R&B `1400–2400 Hz`; pop/EDM `2000–3500 Hz`.\n"
		"- **Reference matching**: `codepositor analyze-ref <ref.wav> --role auto|melody|bass|drums|chords`, `match-assets`, and `compare <cand.wav> <ref.wav>` (all deltas are `candidate - reference`).\n"
		"- **Note about `--bars`**: Sustained notes starting before the slice start bar need `--preroll 1b` (or higher) so they sound naturally inside the rendered window.\n"
	);
}

QString defaultGitignore()
{
	return QStringLiteral(
		"# Codepositor local GUI & cache state\n"
		".codepositor-ui.yaml\n"
		".codepositor-cache/\n"
		"dist/\n"
		"*.bak\n"
	);
}

} // namespace

bool YamlCompileResult::hasErrors() const
{
	return std::any_of(diagnostics.begin(), diagnostics.end(),
		[](const YamlDiagnostic& d) { return d.severity == YamlDiagnostic::Severity::Error; });
}

bool ProjectYamlFormat::isProjectPath(const QString& path)
{
	if (path.isEmpty()) { return false; }
	const QFileInfo fi(path);
	if (fi.isDir())
	{
		return QFileInfo::exists(QDir(fi.absoluteFilePath()).filePath(QString::fromLatin1(RootManifestName)));
	}
	return fi.isFile() && fi.fileName() == QString::fromLatin1(RootManifestName);
}

QString ProjectYamlFormat::resolveProjectRoot(const QString& path)
{
	const QFileInfo fi(path.isEmpty() ? QDir::currentPath() : path);
	if (fi.isFile() && fi.fileName() == QString::fromLatin1(RootManifestName))
	{
		return fi.absolutePath();
	}
	return fi.absoluteFilePath();
}

QString ProjectYamlFormat::globalPresetsDir()
{
	const QString base = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation);
	return QDir(base).filePath(QStringLiteral("codepositor/presets"));
}

QString ProjectYamlFormat::globalSamplesDir()
{
	const QString base = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation);
	return QDir(base).filePath(QStringLiteral("codepositor/samples"));
}

QString ProjectYamlFormat::serializeOutput(const YAML::Node& node, OutputFormat format)
{
	if (format == OutputFormat::Json)
	{
		const QJsonValue val = yamlToJsonValue(node);
		QJsonDocument jdoc;
		if (val.isObject()) { jdoc = QJsonDocument(val.toObject()); }
		else if (val.isArray()) { jdoc = QJsonDocument(val.toArray()); }
		else
		{
			QJsonObject wrapper;
			wrapper.insert(QStringLiteral("value"), val);
			jdoc = QJsonDocument(wrapper);
		}
		return QString::fromUtf8(jdoc.toJson(QJsonDocument::Indented));
	}
	return emitYaml(node);
}

QDomElement ProjectYamlFormat::compileClipFileToDom(const QString& projectRoot, const QString& clipFilePath,
	const QString& trackType, const TimeSig& sig, QDomDocument& doc, std::vector<YamlDiagnostic>& diagnostics)
{
	const YAML::Node node = loadYamlSafe(clipFilePath, diagnostics);
	if (!node || !node.IsMap())
	{
		if (diagnostics.empty())
		{
			addDiagnostic(diagnostics, YamlDiagnostic::Severity::Error, clipFilePath, 1, 1,
				QStringLiteral("Clip file must be a YAML mapping"));
		}
		return QDomElement();
	}

	QString kind = nodeToQString(node["kind"]).trimmed().toLower();
	if (kind.isEmpty())
	{
		if (trackType == QStringLiteral("instrument")) { kind = QStringLiteral("midi"); }
		else if (trackType == QStringLiteral("automation")) { kind = QStringLiteral("automation"); }
		else if (trackType == QStringLiteral("sample")) { kind = QStringLiteral("sample"); }
		else if (trackType == QStringLiteral("pattern")) { kind = QStringLiteral("pattern"); }
		else { kind = QStringLiteral("midi"); }
	}

	tick_t pos = 0;
	if (node["position"])
	{
		const auto parsed = MusicalNotation::parsePosition(nodeToQString(node["position"]), sig);
		if (!parsed.has_value())
		{
			addNodeError(diagnostics, clipFilePath, node["position"],
				QStringLiteral("Invalid clip position: '%1'").arg(nodeToQString(node["position"])));
		}
		else
		{
			pos = *parsed;
		}
	}

	tick_t len = DefaultTicksPerBar;
	if (node["length"])
	{
		const auto parsed = MusicalNotation::parseDuration(nodeToQString(node["length"]), sig);
		if (!parsed.has_value())
		{
			addNodeError(diagnostics, clipFilePath, node["length"],
				QStringLiteral("Invalid clip length: '%1'").arg(nodeToQString(node["length"])));
		}
		else
		{
			len = *parsed;
		}
	}

	const QString clipName = nodeToQString(node["name"], QFileInfo(clipFilePath).completeBaseName());
	const bool muted = node["muted"] ? node["muted"].as<bool>(false) : false;

	if (kind == QStringLiteral("midi"))
	{
		QDomElement el = doc.createElement(QStringLiteral("midiclip"));
		el.setAttribute(QStringLiteral("name"), clipName);
		el.setAttribute(QStringLiteral("pos"), pos);
		el.setAttribute(QStringLiteral("len"), len);
		el.setAttribute(QStringLiteral("muted"), muted ? 1 : 0);
		el.setAttribute(QStringLiteral("steps"), node["steps"] ? node["steps"].as<int>(16) : 16);
		const bool beatClip = node["beat_clip"] ? node["beat_clip"].as<bool>(false) : false;
		el.setAttribute(QStringLiteral("type"), beatClip ? 0 : 1);
		if (node["color"]) { el.setAttribute(QStringLiteral("color"), nodeToQString(node["color"])); }
		el.setAttribute(QStringLiteral("_source_file"), clipFilePath);

		// Optional declarative groove/humanization at clip level
		const double swing = node["swing"] ? node["swing"].as<double>(0.5) : 0.5;
		const QString swingGridStr = nodeToQString(node["swing_grid"], QStringLiteral("1/8"));
		const tick_t swingGridTicks = MusicalNotation::parseDuration(swingGridStr, sig).value_or(24);
		const double humTimingMs = node["humanize_timing_ms"] ? node["humanize_timing_ms"].as<double>(0.0) : 0.0;
		const int humVel = node["humanize_vel"] ? node["humanize_vel"].as<int>(0) : 0;
		uint32_t grooveSeed = node["humanize_seed"]
			? static_cast<uint32_t>(node["humanize_seed"].as<int>(1337))
			: static_cast<uint32_t>(qHash(clipName) ^ 0xA5A55A5Au);
		// Estimate ticks per ms using project BPM if available (fallback 120 BPM)
		double projectBpm = 120.0;
		if (humTimingMs > 0.0)
		{
			const QString manifestPath = QDir(projectRoot).filePath(QString::fromLatin1(RootManifestName));
			if (QFileInfo::exists(manifestPath))
			{
				std::vector<YamlDiagnostic> ignored;
				const YAML::Node root = loadYamlSafe(manifestPath, ignored);
				if (root && root.IsMap() && root["bpm"]) { projectBpm = std::max(20.0, root["bpm"].as<double>(120.0)); }
			}
		}
		const double ticksPerMs = (projectBpm / 60000.0) * (DefaultTicksPerBar / 4.0);
		const double maxTimingTicks = std::max(0.0, humTimingMs * ticksPerMs);

		if (const YAML::Node notes = node["notes"]; notes)
		{
			if (!notes.IsSequence())
			{
				addNodeError(diagnostics, clipFilePath, notes, QStringLiteral("'notes' must be a sequence"));
			}
			else
			{
				for (const auto& n : notes)
				{
					if (!n.IsMap())
					{
						addNodeError(diagnostics, clipFilePath, n, QStringLiteral("Each note entry must be a map"));
						continue;
					}
					const auto nPos = MusicalNotation::parsePosition(nodeToQString(n["at"], QStringLiteral("1:1")), sig);
					if (!nPos.has_value())
					{
						addNodeError(diagnostics, clipFilePath, n["at"],
							QStringLiteral("Invalid note position 'at': '%1'").arg(nodeToQString(n["at"])));
						continue;
					}
					const auto nKey = MusicalNotation::parseNote(nodeToQString(n["note"]));
					if (!nKey.has_value())
					{
						addNodeError(diagnostics, clipFilePath, n["note"],
							QStringLiteral("Invalid pitch 'note': '%1'").arg(nodeToQString(n["note"])));
						continue;
					}
					const auto nLen = MusicalNotation::parseDuration(
						nodeToQString(n["len"], QStringLiteral("1/16")), sig);
					if (!nLen.has_value() || *nLen <= 0)
					{
						addNodeError(diagnostics, clipFilePath, n["len"],
							QStringLiteral("Invalid note duration 'len': '%1'").arg(nodeToQString(n["len"])));
						continue;
					}
					tick_t finalPos = applySwingToTick(*nPos, swing, swingGridTicks);
					if (maxTimingTicks > 0.0)
					{
						finalPos = std::max<tick_t>(0,
							finalPos + static_cast<tick_t>(std::llround(grooveRandSigned(grooveSeed) * maxTimingTicks)));
					}
					int vel = n["vel"] ? n["vel"].as<int>(100) : 100;
					if (humVel > 0)
					{
						vel += static_cast<int>(std::llround(grooveRandSigned(grooveSeed) * humVel));
					}
					vel = std::clamp(vel, 1, 200);
					const int pan = std::clamp(n["pan"] ? n["pan"].as<int>(0) : 0, -100, 100);

					QDomElement noteEl = doc.createElement(QStringLiteral("note"));
					noteEl.setAttribute(QStringLiteral("pos"), finalPos);
					noteEl.setAttribute(QStringLiteral("key"), *nKey);
					noteEl.setAttribute(QStringLiteral("len"), *nLen);
					noteEl.setAttribute(QStringLiteral("vol"), vel);
					noteEl.setAttribute(QStringLiteral("pan"), pan);
					noteEl.setAttribute(QStringLiteral("type"), 0);

					// Optional per-note detune pitch-bend curve
					if (const YAML::Node detune = n["detune"]; detune && detune.IsSequence() && detune.size() > 0)
					{
						QDomElement detClip = doc.createElement(QStringLiteral("automationclip"));
						detClip.setAttribute(QStringLiteral("pos"), 0);
						detClip.setAttribute(QStringLiteral("len"), *nLen);
						detClip.setAttribute(QStringLiteral("prog"), 1);
						detClip.setAttribute(QStringLiteral("tens"), 1);
						detClip.setAttribute(QStringLiteral("mute"), 0);
						for (const auto& pt : detune)
						{
							const auto ptPos = MusicalNotation::parseDuration(
								nodeToQString(pt["at"], QStringLiteral("0")), sig);
							if (!ptPos.has_value())
							{
								addNodeError(diagnostics, clipFilePath, pt,
									QStringLiteral("Invalid detune point 'at': '%1'").arg(nodeToQString(pt["at"])));
								continue;
							}
							const double semi = pt["semitones"] ? pt["semitones"].as<double>(0.0) : 0.0;
							QDomElement tEl = doc.createElement(QStringLiteral("time"));
							tEl.setAttribute(QStringLiteral("pos"), *ptPos);
							tEl.setAttribute(QStringLiteral("value"), semi);
							tEl.setAttribute(QStringLiteral("outValue"), semi);
							detClip.appendChild(tEl);
						}
						noteEl.appendChild(detClip);
					}

					el.appendChild(noteEl);
				}
			}
		}
		return el;
	}

	if (kind == QStringLiteral("automation"))
	{
		QDomElement el = doc.createElement(QStringLiteral("automationclip"));
		el.setAttribute(QStringLiteral("name"), clipName);
		el.setAttribute(QStringLiteral("pos"), pos);
		el.setAttribute(QStringLiteral("len"), len);
		el.setAttribute(QStringLiteral("mute"), muted ? 1 : 0);
		const QString prog = nodeToQString(node["progression"], QStringLiteral("linear")).toLower();
		const int progCode = (prog == QStringLiteral("discrete") ? 0 : (prog == QStringLiteral("cubic") ? 2 : 1));
		el.setAttribute(QStringLiteral("prog"), progCode);
		el.setAttribute(QStringLiteral("tens"), node["tension"] ? node["tension"].as<double>(1.0) : 1.0);
		if (node["color"]) { el.setAttribute(QStringLiteral("color"), nodeToQString(node["color"])); }

		if (const YAML::Node points = node["points"]; points && points.IsSequence())
		{
			for (const auto& pt : points)
			{
				const auto ptPos = MusicalNotation::parsePosition(nodeToQString(pt["at"], QStringLiteral("1:1")), sig);
				if (!ptPos.has_value())
				{
					addNodeError(diagnostics, clipFilePath, pt,
						QStringLiteral("Invalid automation point 'at': '%1'").arg(nodeToQString(pt["at"])));
					continue;
				}
				const double val = pt["value"] ? pt["value"].as<double>(0.0) : 0.0;
				const double outVal = pt["out_value"] ? pt["out_value"].as<double>(val) : val;
				QDomElement tEl = doc.createElement(QStringLiteral("time"));
				tEl.setAttribute(QStringLiteral("pos"), *ptPos);
				tEl.setAttribute(QStringLiteral("value"), val);
				tEl.setAttribute(QStringLiteral("outValue"), outVal);
				el.appendChild(tEl);
			}
		}

		if (const YAML::Node targets = node["targets"]; targets && targets.IsSequence())
		{
			for (const auto& tNode : targets)
			{
				QDomElement obj = doc.createElement(QStringLiteral("object"));
				obj.setAttribute(QStringLiteral("semantic_target"), nodeToQString(tNode));
				el.appendChild(obj);
			}
		}
		return el;
	}

	if (kind == QStringLiteral("sample"))
	{
		QDomElement el = doc.createElement(QStringLiteral("sampleclip"));
		el.setAttribute(QStringLiteral("name"), clipName);
		el.setAttribute(QStringLiteral("pos"), pos);
		el.setAttribute(QStringLiteral("len"), len);
		el.setAttribute(QStringLiteral("muted"), muted ? 1 : 0);
		const QString src = nodeToQString(node["src"]);
		if (!src.isEmpty())
		{
			bool bareFallback = false;
			const QString resolved = resolveSamplePath(projectRoot, src, &bareFallback);
			if (resolved.isEmpty())
			{
				addNodeError(diagnostics, clipFilePath, node["src"],
					QStringLiteral("Sample file not found: '%1' (use 'samples/<file>' for project samples or a valid factory sample path)")
						.arg(src));
				el.setAttribute(QStringLiteral("src"), src);
			}
			else
			{
				if (bareFallback)
				{
					addNodeWarning(diagnostics, clipFilePath, node["src"],
						QStringLiteral("Resolved sample '%1' to 'samples/%1'; prefer explicit 'samples/%1'").arg(src));
				}
				el.setAttribute(QStringLiteral("src"), resolved);
			}
		}
		else
		{
			el.setAttribute(QStringLiteral("src"), src);
		}
		if (node["offset"])
		{
			if (const auto off = MusicalNotation::parseDuration(nodeToQString(node["offset"]), sig); off.has_value())
			{
				el.setAttribute(QStringLiteral("off"), *off);
			}
		}
		return el;
	}

	if (kind == QStringLiteral("pattern"))
	{
		QDomElement el = doc.createElement(QStringLiteral("patternclip"));
		el.setAttribute(QStringLiteral("name"), clipName);
		el.setAttribute(QStringLiteral("pos"), pos);
		el.setAttribute(QStringLiteral("len"), len);
		el.setAttribute(QStringLiteral("muted"), muted ? 1 : 0);
		return el;
	}

	addNodeError(diagnostics, clipFilePath, node, QStringLiteral("Unsupported clip kind: ") + kind);
	return QDomElement();
}

QDomElement ProjectYamlFormat::compileTrackDirToDom(const QString& projectRoot, const QString& trackDirPath,
	const TimeSig& sig, QDomDocument& doc, std::vector<YamlDiagnostic>& diagnostics)
{
	const QString trackFile = QDir(trackDirPath).filePath(QStringLiteral("track.yaml"));
	const YAML::Node node = loadYamlSafe(trackFile, diagnostics);
	if (!node || !node.IsMap())
	{
		if (diagnostics.empty())
		{
			addDiagnostic(diagnostics, YamlDiagnostic::Severity::Error, trackFile, 1, 1,
				QStringLiteral("track.yaml must be a YAML mapping"));
		}
		return QDomElement();
	}

	const QString typeStr = nodeToQString(node["type"], QStringLiteral("instrument"));
	const int typeCode = trackTypeFromString(typeStr);
	if (typeCode < 0)
	{
		addNodeError(diagnostics, trackFile, node["type"], QStringLiteral("Invalid track type: ") + typeStr);
		return QDomElement();
	}

	QDomElement trackEl = doc.createElement(QStringLiteral("track"));
	trackEl.setAttribute(QStringLiteral("name"),
		nodeToQString(node["name"], QFileInfo(trackDirPath).fileName()));
	trackEl.setAttribute(QStringLiteral("type"), typeCode);
	trackEl.setAttribute(QStringLiteral("muted"), (node["muted"] ? node["muted"].as<bool>(false) : false) ? 1 : 0);
	trackEl.setAttribute(QStringLiteral("solo"), (node["solo"] ? node["solo"].as<bool>(false) : false) ? 1 : 0);
	if (node["color"]) { trackEl.setAttribute(QStringLiteral("color"), nodeToQString(node["color"])); }

	// Optional reusable preset inheritance
	YAML::Node presetNode;
	if (node["preset"])
	{
		const QString presetRef = nodeToQString(node["preset"]);
		const QString resolved = resolvePresetPath(projectRoot, presetRef);
		if (resolved.isEmpty())
		{
			addNodeError(diagnostics, trackFile, node["preset"],
				QStringLiteral("Preset file not found: ") + presetRef);
		}
		else
		{
			presetNode = loadYamlSafe(resolved, diagnostics);
		}
	}

	if (typeCode == 0) // InstrumentTrack
	{
		QDomElement itEl = doc.createElement(QStringLiteral("instrumenttrack"));
		const auto pickNode = [&](const char* key) -> YAML::Node
		{
			if (node[key]) { return node[key]; }
			if (presetNode && presetNode[key]) { return presetNode[key]; }
			return YAML::Node();
		};

		itEl.setAttribute(QStringLiteral("vol"), pickNode("vol") ? pickNode("vol").as<double>(100.0) : 100.0);
		itEl.setAttribute(QStringLiteral("pan"), pickNode("pan") ? pickNode("pan").as<double>(0.0) : 0.0);
		itEl.setAttribute(QStringLiteral("pitch"), pickNode("pitch") ? pickNode("pitch").as<double>(0.0) : 0.0);
		itEl.setAttribute(QStringLiteral("pitchrange"),
			pickNode("pitch_range") ? pickNode("pitch_range").as<int>(1) : 1);
		itEl.setAttribute(QStringLiteral("mixch"),
			pickNode("mixer_channel") ? pickNode("mixer_channel").as<int>(0) : 0);
		const QString baseNoteStr = nodeToQString(pickNode("base_note"), QStringLiteral("A3"));
		const int baseNote = MusicalNotation::parseNote(baseNoteStr).value_or(57);
		itEl.setAttribute(QStringLiteral("basenote"), baseNote);
		itEl.setAttribute(QStringLiteral("usemasterpitch"),
			(pickNode("use_master_pitch") ? pickNode("use_master_pitch").as<bool>(true) : true) ? 1 : 0);

		const QString instName = nodeToQString(pickNode("instrument"), QStringLiteral("tripleoscillator"));
		QDomElement instWrapper = doc.createElement(QStringLiteral("instrument"));
		instWrapper.setAttribute(QStringLiteral("name"), instName);

		QDomElement instBody = doc.createElement(instName);
		// Base preset raw/params
		if (presetNode && presetNode["instrument_raw"])
		{
			yamlToXmlElement(presetNode["instrument_raw"], projectRoot, trackFile, doc, instBody, diagnostics);
		}
		if (node["instrument_raw"])
		{
			yamlToXmlElement(node["instrument_raw"], projectRoot, trackFile, doc, instBody, diagnostics);
		}
		// Clean human-editable params override (including Xpressive o1/o2/w1..w3/a1..a3)
		const auto applyParams = [&](const YAML::Node& params)
		{
			if (!params || !params.IsMap()) { return; }
			for (const auto& kv : params)
			{
				const QString key = nodeToQString(kv.first);
				const YAML::Node valNode = kv.second;
				if (valNode.IsMap() && valNode["blob"])
				{
					const QString relBlob = nodeToQString(valNode["blob"]);
					QFile bf(QDir(projectRoot).filePath(relBlob));
					if (!bf.open(QIODevice::ReadOnly))
					{
						addNodeError(diagnostics, trackFile, valNode,
							QStringLiteral("Missing blob file: ") + relBlob);
						continue;
					}
					instBody.setAttribute(key, QString::fromUtf8(bf.readAll()));
				}
				else
				{
					instBody.setAttribute(key, nodeToQString(valNode));
				}
			}
		};
		if (presetNode && presetNode["params"]) { applyParams(presetNode["params"]); }
		if (node["params"]) { applyParams(node["params"]); }

		// Resolve & validate audiofileprocessor `src` sample path so rendering works from any CWD
		if (instName.toLower() == QStringLiteral("audiofileprocessor") && instBody.hasAttribute(QStringLiteral("src")))
		{
			const QString rawSrc = instBody.attribute(QStringLiteral("src"));
			if (!rawSrc.isEmpty())
			{
				bool bareFallback = false;
				const QString resolved = resolveSamplePath(projectRoot, rawSrc, &bareFallback);
				const YAML::Node srcNode = (node["params"] && node["params"]["src"]) ? node["params"]["src"] : node;
				if (resolved.isEmpty())
				{
					addNodeError(diagnostics, trackFile, srcNode,
						QStringLiteral("Sample file not found for audiofileprocessor: '%1' (expected 'samples/<file>' or factory sample path)")
							.arg(rawSrc));
				}
				else
				{
					if (bareFallback)
					{
						addNodeWarning(diagnostics, trackFile, srcNode,
							QStringLiteral("Resolved sample '%1' to 'samples/%1'; prefer explicit 'samples/%1'").arg(rawSrc));
					}
					instBody.setAttribute(QStringLiteral("src"), resolved);
				}
			}
		}

		instWrapper.appendChild(instBody);
		itEl.appendChild(instWrapper);

		// Optional eldata / arpeggiator / chordcreator / midiport
		for (const char* subTag : {"eldata", "arpeggiator", "chordcreator", "midiport"})
		{
			const YAML::Node subNode = pickNode(subTag);
			if (subNode && subNode.IsMap())
			{
				QDomElement subEl = doc.createElement(QString::fromLatin1(subTag));
				yamlToXmlElement(subNode, projectRoot, trackFile, doc, subEl, diagnostics);
				itEl.appendChild(subEl);
			}
		}

		// FX chain
		const YAML::Node fxNode = pickNode("fx_chain");
		if (fxNode && fxNode.IsMap())
		{
			itEl.appendChild(yamlToFxChainDom(fxNode, projectRoot, trackFile, doc, diagnostics));
		}

		trackEl.appendChild(itEl);
	}
	else if (typeCode == 2) // SampleTrack
	{
		QDomElement stEl = doc.createElement(QStringLiteral("sampletrack"));
		stEl.setAttribute(QStringLiteral("vol"), node["vol"] ? node["vol"].as<double>(100.0) : 100.0);
		stEl.setAttribute(QStringLiteral("pan"), node["pan"] ? node["pan"].as<double>(0.0) : 0.0);
		stEl.setAttribute(QStringLiteral("mixch"), node["mixer_channel"] ? node["mixer_channel"].as<int>(0) : 0);
		if (node["fx_chain"] && node["fx_chain"].IsMap())
		{
			stEl.appendChild(yamlToFxChainDom(node["fx_chain"], projectRoot, trackFile, doc, diagnostics));
		}
		trackEl.appendChild(stEl);
	}
	else if (typeCode == 5) // AutomationTrack
	{
		QDomElement atEl = doc.createElement(QStringLiteral("automationtrack"));
		trackEl.appendChild(atEl);
	}
	else if (typeCode == 1) // PatternTrack
	{
		QDomElement ptEl = doc.createElement(QStringLiteral("patterntrack"));
		if (node["pattern_store_raw"] && node["pattern_store_raw"].IsMap())
		{
			QDomElement tc = doc.createElement(QStringLiteral("trackcontainer"));
			yamlToXmlElement(node["pattern_store_raw"], projectRoot, trackFile, doc, tc, diagnostics);
			ptEl.appendChild(tc);
		}
		trackEl.appendChild(ptEl);
	}

	// Compile all clip YAML files inside <trackDir>/clips/
	const QDir clipsDir(QDir(trackDirPath).filePath(QStringLiteral("clips")));
	if (clipsDir.exists())
	{
		QStringList clipFiles = clipsDir.entryList({QStringLiteral("*.yaml"), QStringLiteral("*.yml")},
			QDir::Files, QDir::Name);
		for (const QString& clipFile : clipFiles)
		{
			QDomElement clipEl = compileClipFileToDom(projectRoot, clipsDir.filePath(clipFile),
				typeStr, sig, doc, diagnostics);
			if (!clipEl.isNull())
			{
				trackEl.appendChild(clipEl);
			}
		}
	}

	return trackEl;
}

QDomElement ProjectYamlFormat::compileMixerChannelToDom(const QString& projectRoot, const QString& channelFilePath,
	QDomDocument& doc, std::vector<YamlDiagnostic>& diagnostics)
{
	const YAML::Node node = loadYamlSafe(channelFilePath, diagnostics);
	if (!node || !node.IsMap())
	{
		if (diagnostics.empty())
		{
			addDiagnostic(diagnostics, YamlDiagnostic::Severity::Error, channelFilePath, 1, 1,
				QStringLiteral("Mixer channel file must be a YAML mapping"));
		}
		return QDomElement();
	}

	QDomElement mixch = doc.createElement(QStringLiteral("mixerchannel"));
	mixch.setAttribute(QStringLiteral("num"), node["index"] ? node["index"].as<int>(0) : 0);
	mixch.setAttribute(QStringLiteral("name"),
		nodeToQString(node["name"], QFileInfo(channelFilePath).completeBaseName()));
	mixch.setAttribute(QStringLiteral("volume"), node["volume"] ? node["volume"].as<double>(1.0) : 1.0);
	mixch.setAttribute(QStringLiteral("muted"), (node["muted"] ? node["muted"].as<bool>(false) : false) ? 1 : 0);
	mixch.setAttribute(QStringLiteral("soloed"), (node["soloed"] ? node["soloed"].as<bool>(false) : false) ? 1 : 0);
	if (node["color"]) { mixch.setAttribute(QStringLiteral("color"), nodeToQString(node["color"])); }

	if (node["fx_chain"] && node["fx_chain"].IsMap())
	{
		mixch.appendChild(yamlToFxChainDom(node["fx_chain"], projectRoot, channelFilePath, doc, diagnostics));
	}
	else
	{
		QDomElement fx = doc.createElement(QStringLiteral("fxchain"));
		fx.setAttribute(QStringLiteral("enabled"), 0);
		fx.setAttribute(QStringLiteral("numofeffects"), 0);
		mixch.appendChild(fx);
	}

	if (const YAML::Node sends = node["sends"]; sends && sends.IsSequence())
	{
		for (const auto& s : sends)
		{
			if (!s.IsMap() || !s["channel"]) { continue; }
			QDomElement sendEl = doc.createElement(QStringLiteral("send"));
			sendEl.setAttribute(QStringLiteral("channel"), s["channel"].as<int>(0));
			sendEl.setAttribute(QStringLiteral("amount"), s["amount"] ? s["amount"].as<double>(1.0) : 1.0);
			mixch.appendChild(sendEl);
		}
	}

	return mixch;
}

YamlCompileResult ProjectYamlFormat::compileFile(const QString& projectRoot, const QString& filePath)
{
	YamlCompileResult res;
	res.projectRoot = resolveProjectRoot(projectRoot);
	const QFileInfo fi(filePath);
	const QString absFile = fi.isAbsolute() ? fi.absoluteFilePath() : QDir(res.projectRoot).filePath(filePath);

	if (!QFileInfo::exists(absFile))
	{
		addDiagnostic(res.diagnostics, YamlDiagnostic::Severity::Error, absFile, 0, 0,
			QStringLiteral("File does not exist"));
		return res;
	}

	// Read project time signature if project.yaml exists
	TimeSig sig(4, 4);
	const QString manifestPath = QDir(res.projectRoot).filePath(QString::fromLatin1(RootManifestName));
	if (QFileInfo::exists(manifestPath))
	{
		std::vector<YamlDiagnostic> ignored;
		const YAML::Node root = loadYamlSafe(manifestPath, ignored);
		if (root && root.IsMap() && root["time_signature"])
		{
			const QStringList ts = nodeToQString(root["time_signature"]).split(QLatin1Char('/'));
			if (ts.size() == 2)
			{
				const int num = ts[0].toInt();
				const int den = ts[1].toInt();
				if (num > 0 && den > 0) { sig = TimeSig(num, den); }
			}
		}
	}

	QDomDocument doc(QStringLiteral("codepositor-unit"));
	const QString relPath = QDir(res.projectRoot).relativeFilePath(absFile);

	if (fi.fileName() == QString::fromLatin1(RootManifestName))
	{
		const YAML::Node root = loadYamlSafe(absFile, res.diagnostics);
		if (root && root.IsMap())
		{
			res.projectName = nodeToQString(root["name"], QFileInfo(res.projectRoot).fileName());
			res.bpm = root["bpm"] ? root["bpm"].as<float>(120.0f) : 120.0f;
			if (res.bpm <= 0.0f || res.bpm > 999.0f)
			{
				addNodeError(res.diagnostics, absFile, root["bpm"], QStringLiteral("BPM must be between 1 and 999"));
			}
			if (root["key"])
			{
				res.keySignature = nodeToQString(root["key"]);
				if (!MusicalNotation::parseScale(res.keySignature).has_value())
				{
					addNodeError(res.diagnostics, absFile, root["key"],
						QStringLiteral("Invalid key/scale signature: '%1'").arg(res.keySignature));
				}
			}
		}
	}
	else if (relPath.startsWith(QStringLiteral("mixer/")))
	{
		QDomElement el = compileMixerChannelToDom(res.projectRoot, absFile, doc, res.diagnostics);
		if (!el.isNull()) { doc.appendChild(el); }
	}
	else if (fi.fileName() == QStringLiteral("track.yaml"))
	{
		QDomElement el = compileTrackDirToDom(res.projectRoot, fi.absolutePath(), sig, doc, res.diagnostics);
		if (!el.isNull()) { doc.appendChild(el); }
	}
	else if (relPath.contains(QStringLiteral("/clips/")))
	{
		QString trackType = QStringLiteral("instrument");
		const QString parentTrackYaml = QDir(fi.absolutePath() + QStringLiteral("/.."))
			.filePath(QStringLiteral("track.yaml"));
		if (QFileInfo::exists(parentTrackYaml))
		{
			std::vector<YamlDiagnostic> ignored;
			const YAML::Node tn = loadYamlSafe(parentTrackYaml, ignored);
			if (tn && tn["type"]) { trackType = nodeToQString(tn["type"], trackType); }
		}
		QDomElement el = compileClipFileToDom(res.projectRoot, absFile, trackType, sig, doc, res.diagnostics);
		if (!el.isNull())
		{
			el.removeAttribute(QStringLiteral("_source_file"));
			doc.appendChild(el);
		}
	}
	else if (fi.fileName().endsWith(QStringLiteral(".preset.yaml")))
	{
		const YAML::Node preset = loadYamlSafe(absFile, res.diagnostics);
		if (preset && preset.IsMap() && !preset["instrument"])
		{
			addNodeError(res.diagnostics, absFile, preset,
				QStringLiteral("Preset file missing required 'instrument' field"));
		}
	}
	else
	{
		loadYamlSafe(absFile, res.diagnostics);
	}

	res.ok = !res.hasErrors();
	if (!doc.documentElement().isNull()) { res.compiledXml = doc.toByteArray(2); }
	return res;
}

YamlCompileResult ProjectYamlFormat::compileProject(const QString& projectPath, bool includeUiState)
{
	YamlCompileResult res;
	res.projectRoot = resolveProjectRoot(projectPath);
	const QString manifestPath = QDir(res.projectRoot).filePath(QString::fromLatin1(RootManifestName));

	if (!QFileInfo::exists(manifestPath))
	{
		addDiagnostic(res.diagnostics, YamlDiagnostic::Severity::Error, manifestPath, 0, 0,
			QStringLiteral("Missing project.yaml in '%1'").arg(res.projectRoot));
		return res;
	}

	const YAML::Node root = loadYamlSafe(manifestPath, res.diagnostics);
	if (!root || !root.IsMap())
	{
		return res;
	}

	res.projectName = nodeToQString(root["name"], QFileInfo(res.projectRoot).fileName());
	res.bpm = root["bpm"] ? root["bpm"].as<float>(120.0f) : 120.0f;
	if (res.bpm <= 0.0f || res.bpm > 999.0f)
	{
		addNodeError(res.diagnostics, manifestPath, root["bpm"], QStringLiteral("BPM must be between 1 and 999"));
	}

	if (root["time_signature"])
	{
		const QStringList ts = nodeToQString(root["time_signature"]).split(QLatin1Char('/'));
		if (ts.size() == 2)
		{
			const int num = ts[0].toInt();
			const int den = ts[1].toInt();
			if (num > 0 && den > 0)
			{
				res.timeSigNum = num;
				res.timeSigDen = den;
			}
			else
			{
				addNodeError(res.diagnostics, manifestPath, root["time_signature"],
					QStringLiteral("Invalid time_signature (expected e.g. '4/4')"));
			}
		}
	}
	const TimeSig sig(res.timeSigNum, res.timeSigDen);

	std::optional<ScaleSpec> projectScale;
	if (root["key"])
	{
		res.keySignature = nodeToQString(root["key"]);
		projectScale = MusicalNotation::parseScale(res.keySignature);
		if (!projectScale.has_value())
		{
			addNodeError(res.diagnostics, manifestPath, root["key"],
				QStringLiteral("Invalid key/scale signature: '%1'").arg(res.keySignature));
		}
	}

	// Build LMMS DataFile XML document
	DataFile dataFile(DataFile::Type::SongProject);
	QDomElement head = dataFile.head();
	head.setAttribute(QStringLiteral("bpm"), res.bpm);
	head.setAttribute(QStringLiteral("timesig_numerator"), res.timeSigNum);
	head.setAttribute(QStringLiteral("timesig_denominator"), res.timeSigDen);
	head.setAttribute(QStringLiteral("mastervol"),
		root["master_volume"] ? root["master_volume"].as<double>(100.0) : 100.0);
	head.setAttribute(QStringLiteral("masterpitch"),
		root["master_pitch"] ? root["master_pitch"].as<int>(0) : 0);

	QDomElement content = dataFile.content();

	// Compile mixer channels
	QDomElement mixerEl = dataFile.createElement(QStringLiteral("mixer"));
	std::set<int> validMixerIndices = {0};
	std::map<int, QString> mixerIndexToFile;
	std::map<int, std::vector<int>> mixerSendGraph;
	const QDir mixerDir(QDir(res.projectRoot).filePath(QStringLiteral("mixer")));
	if (mixerDir.exists())
	{
		const QStringList mixerFiles = mixerDir.entryList({QStringLiteral("*.yaml"), QStringLiteral("*.yml")},
			QDir::Files, QDir::Name);
		for (const QString& mf : mixerFiles)
		{
			const QString mPath = mixerDir.filePath(mf);
			QDomElement chEl = compileMixerChannelToDom(res.projectRoot, mPath, dataFile, res.diagnostics);
			if (!chEl.isNull())
			{
				const int chIdx = chEl.attribute(QStringLiteral("num")).toInt();
				validMixerIndices.insert(chIdx);
				mixerIndexToFile[chIdx] = mPath;
				for (QDomElement s = chEl.firstChildElement(QStringLiteral("send"));
					!s.isNull();
					s = s.nextSiblingElement(QStringLiteral("send")))
				{
					mixerSendGraph[chIdx].push_back(s.attribute(QStringLiteral("channel")).toInt());
				}
				mixerEl.appendChild(chEl);
			}
		}
	}
	// Validate mixer sends: check missing targets, outgoing master sends, and routing cycles
	for (const auto& [srcCh, targets] : mixerSendGraph)
	{
		const QString& srcFile = mixerIndexToFile[srcCh];
		if (srcCh == 0 && !targets.empty())
		{
			addDiagnostic(res.diagnostics, YamlDiagnostic::Severity::Error, srcFile, 0, 0,
				QStringLiteral("Master mixer channel (index 0) cannot have outgoing sends"));
		}
		for (int dstCh : targets)
		{
			if (dstCh == srcCh)
			{
				addDiagnostic(res.diagnostics, YamlDiagnostic::Severity::Error, srcFile, 0, 0,
					QStringLiteral("Mixer channel %1 cannot send to itself").arg(srcCh));
			}
			else if (validMixerIndices.count(dstCh) == 0)
			{
				addDiagnostic(res.diagnostics, YamlDiagnostic::Severity::Warning, srcFile, 0, 0,
					QStringLiteral("Mixer channel %1 sends to channel %2 which has no YAML definition")
						.arg(srcCh).arg(dstCh));
			}
		}
	}
	// DFS cycle detection across mixer send graph
	{
		std::map<int, int> color; // 0=unvisited, 1=visiting, 2=done
		std::function<bool(int)> hasCycle = [&](int u) -> bool
		{
			color[u] = 1;
			if (const auto it = mixerSendGraph.find(u); it != mixerSendGraph.end())
			{
				for (int v : it->second)
				{
					if (color[v] == 1) { return true; }
					if (color[v] == 0 && hasCycle(v)) { return true; }
				}
			}
			color[u] = 2;
			return false;
		};
		for (const auto& [chIdx, _] : mixerSendGraph)
		{
			if (color[chIdx] == 0 && hasCycle(chIdx))
			{
				addDiagnostic(res.diagnostics, YamlDiagnostic::Severity::Error, mixerIndexToFile[chIdx], 0, 0,
					QStringLiteral("Cycle detected in mixer sends involving channel %1").arg(chIdx));
				break;
			}
		}
	}
	if (mixerEl.firstChildElement().isNull())
	{
		QDomElement master = dataFile.createElement(QStringLiteral("mixerchannel"));
		master.setAttribute(QStringLiteral("num"), 0);
		master.setAttribute(QStringLiteral("name"), QStringLiteral("Master"));
		master.setAttribute(QStringLiteral("volume"), 1.0);
		master.setAttribute(QStringLiteral("muted"), 0);
		master.setAttribute(QStringLiteral("soloed"), 0);
		QDomElement fx = dataFile.createElement(QStringLiteral("fxchain"));
		fx.setAttribute(QStringLiteral("enabled"), 0);
		fx.setAttribute(QStringLiteral("numofeffects"), 0);
		master.appendChild(fx);
		mixerEl.appendChild(master);
	}

	// Determine ordered list of track directories
	QStringList trackDirs;
	std::set<QString> seenSlugs;
	const QDir tracksRoot(QDir(res.projectRoot).filePath(QStringLiteral("tracks")));
	if (const YAML::Node trackOrder = root["tracks"]; trackOrder && trackOrder.IsSequence())
	{
		for (const auto& tEntry : trackOrder)
		{
			const QString slug = nodeToQString(tEntry);
			if (!seenSlugs.insert(slug).second)
			{
				addNodeError(res.diagnostics, manifestPath, tEntry,
					QStringLiteral("Duplicate track slug in project.yaml: '%1'").arg(slug));
				continue;
			}
			const QString dirPath = tracksRoot.filePath(slug);
			if (!QFileInfo::exists(QDir(dirPath).filePath(QStringLiteral("track.yaml"))))
			{
				addNodeError(res.diagnostics, manifestPath, tEntry,
					QStringLiteral("Track directory missing track.yaml: tracks/%1").arg(slug));
				continue;
			}
			trackDirs.append(dirPath);
		}
	}
	// Also discover any unlisted tracks alphabetically
	if (tracksRoot.exists())
	{
		for (const QString& sub : tracksRoot.entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name))
		{
			if (seenSlugs.count(sub) == 0 && QFileInfo::exists(tracksRoot.filePath(sub + QStringLiteral("/track.yaml"))))
			{
				trackDirs.append(tracksRoot.filePath(sub));
				seenSlugs.insert(sub);
			}
		}
	}

	QDomElement tc = dataFile.createElement(QStringLiteral("trackcontainer"));
	tc.setAttribute(QStringLiteral("type"), QStringLiteral("song"));

	for (const QString& tDir : trackDirs)
	{
		QDomElement tEl = compileTrackDirToDom(res.projectRoot, tDir, sig, dataFile, res.diagnostics);
		if (tEl.isNull()) { continue; }
		res.trackSlugs.append(QFileInfo(tDir).fileName());

		// Link check: mixer channel existence (instrument and sample tracks)
		const QDomElement itEl = tEl.firstChildElement(QStringLiteral("instrumenttrack"));
		const QDomElement stEl = tEl.firstChildElement(QStringLiteral("sampletrack"));
		const QDomElement routedEl = !itEl.isNull() ? itEl : stEl;
		if (!routedEl.isNull())
		{
			const int mch = routedEl.attribute(QStringLiteral("mixch"), QStringLiteral("0")).toInt();
			if (validMixerIndices.count(mch) == 0)
			{
				addDiagnostic(res.diagnostics, YamlDiagnostic::Severity::Warning,
					QDir(tDir).filePath(QStringLiteral("track.yaml")), 0, 0,
					QStringLiteral("References mixer channel %1 which has no YAML definition").arg(mch));
			}
		}

		// Optional harmonic scale check (with exact clip file path & offending notes)
		const bool preferFlats = projectScale.has_value()
			&& (projectScale->rootName.contains(QLatin1Char('b')) || projectScale->rootName == QStringLiteral("F"));
		for (QDomElement clip = tEl.firstChildElement(QStringLiteral("midiclip"));
			!clip.isNull();
			clip = clip.nextSiblingElement(QStringLiteral("midiclip")))
		{
			const QString clipSrcFile = clip.attribute(QStringLiteral("_source_file"),
				QDir(tDir).filePath(QStringLiteral("clips")));
			clip.removeAttribute(QStringLiteral("_source_file"));

			if (projectScale.has_value())
			{
				int outOfScale = 0;
				QStringList offending;
				for (QDomElement n = clip.firstChildElement(QStringLiteral("note"));
					!n.isNull();
					n = n.nextSiblingElement(QStringLiteral("note")))
				{
					const int key = n.attribute(QStringLiteral("key")).toInt();
					if (!MusicalNotation::isNoteInScale(key, *projectScale))
					{
						++outOfScale;
						if (offending.size() < 8)
						{
							const tick_t nPos = n.attribute(QStringLiteral("pos")).toInt();
							offending.append(QStringLiteral("%1@%2")
								.arg(MusicalNotation::formatNote(key, preferFlats),
									MusicalNotation::formatPosition(nPos, sig)));
						}
					}
				}
				if (outOfScale > 0)
				{
					QString detail = offending.join(QStringLiteral(", "));
					if (outOfScale > offending.size())
					{
						detail += QStringLiteral(" (+%1 more)").arg(outOfScale - offending.size());
					}
					addDiagnostic(res.diagnostics, YamlDiagnostic::Severity::Warning,
						clipSrcFile, 0, 0,
						QStringLiteral("Clip '%1' contains %2 note(s) outside project key '%3': %4")
							.arg(clip.attribute(QStringLiteral("name")))
							.arg(outOfScale)
							.arg(res.keySignature, detail));
				}
			}
		}

		tc.appendChild(tEl);
	}

	content.appendChild(tc);
	content.appendChild(mixerEl);

	// Restore optional controllers / scales / keymaps if present
	for (const char* extra : {"controllers", "scales", "keymaps"})
	{
		if (root[extra] && root[extra].IsMap())
		{
			QDomElement extraEl = dataFile.createElement(QString::fromLatin1(extra));
			yamlToXmlElement(root[extra], res.projectRoot, manifestPath, dataFile, extraEl, res.diagnostics);
			content.appendChild(extraEl);
		}
	}

	// Auto-assign unique JO-IDs to any AutomatableModel child elements missing a non-zero id
	// (e.g., manually authored children: [{tag: threshold, attrs: {value: -16}}])
	{
		std::set<jo_id_t> usedIds;
		std::function<void(const QDomElement&)> collectUsedIds = [&](const QDomElement& el)
		{
			if (el.hasAttribute(QStringLiteral("id")))
			{
				const jo_id_t idVal = el.attribute(QStringLiteral("id")).toInt();
				if (idVal > 0) { usedIds.insert(idVal); }
			}
			for (QDomElement c = el.firstChildElement(); !c.isNull(); c = c.nextSiblingElement())
			{
				collectUsedIds(c);
			}
		};
		collectUsedIds(content);

		jo_id_t autoId = 50000;
		auto allocAutoId = [&]() -> jo_id_t
		{
			while (usedIds.count(autoId) > 0) { ++autoId; }
			usedIds.insert(autoId);
			return autoId++;
		};

		std::function<void(QDomElement&)> ensureChildModelIds = [&](QDomElement& el)
		{
			for (QDomElement c = el.firstChildElement(); !c.isNull(); c = c.nextSiblingElement())
			{
				const QString tag = c.tagName();
				if (c.firstChildElement().isNull() && c.hasAttribute(QStringLiteral("value"))
					&& tag != QStringLiteral("time") && tag != QStringLiteral("attribute")
					&& tag != QStringLiteral("object"))
				{
					const jo_id_t curId = c.attribute(QStringLiteral("id"), QStringLiteral("0")).toInt();
					if (curId == 0)
					{
						c.setAttribute(QStringLiteral("id"), allocAutoId());
					}
				}
				else
				{
					ensureChildModelIds(c);
				}
			}
		};
		ensureChildModelIds(content);
	}

	// Stage 2 Link: resolve semantic automation targets to deterministic jo_id_t IDs
	std::map<QString, jo_id_t> semanticToId;
	jo_id_t nextId = 10000;
	auto assignSemanticId = [&](QDomElement targetEl, const QString& semanticPath)
	{
		if (semanticToId.count(semanticPath) == 0)
		{
			semanticToId[semanticPath] = nextId++;
		}
		targetEl.setAttribute(QStringLiteral("id"), semanticToId[semanticPath]);
	};

	// Index track elements by slug for semantic target binding
	int trackIdx = 0;
	for (QDomElement t = tc.firstChildElement(QStringLiteral("track"));
		!t.isNull();
		t = t.nextSiblingElement(QStringLiteral("track")), ++trackIdx)
	{
		const QString slug = trackIdx < trackDirs.size()
			? QFileInfo(trackDirs[trackIdx]).fileName()
			: MusicalNotation::slugify(t.attribute(QStringLiteral("name")));
		assignSemanticId(t, QStringLiteral("tracks/") + slug);
		if (QDomElement it = t.firstChildElement(QStringLiteral("instrumenttrack")); !it.isNull())
		{
			assignSemanticId(it, QStringLiteral("tracks/") + slug + QStringLiteral("/instrumenttrack"));
		}
	}

	// Resolve <object semantic_target="..."/> inside automation clips
	QDomNodeList autoObjs = dataFile.elementsByTagName(QStringLiteral("object"));
	for (int i = 0; i < autoObjs.count(); ++i)
	{
		QDomElement obj = autoObjs.at(i).toElement();
		if (obj.hasAttribute(QStringLiteral("semantic_target")))
		{
			const QString target = obj.attribute(QStringLiteral("semantic_target"));
			if (target.startsWith(QStringLiteral("id:")))
			{
				obj.setAttribute(QStringLiteral("id"), target.mid(3));
			}
			else if (const auto it = semanticToId.find(target); it != semanticToId.end())
			{
				obj.setAttribute(QStringLiteral("id"), it->second);
			}
			obj.removeAttribute(QStringLiteral("semantic_target"));
		}
	}

	// Optional UI layout state from .codepositor-ui.yaml
	if (includeUiState)
	{
		const QString uiFile = QDir(res.projectRoot).filePath(QString::fromLatin1(UiStateFileName));
		if (QFileInfo::exists(uiFile))
		{
			std::vector<YamlDiagnostic> uiIgnored;
			const YAML::Node uiNode = loadYamlSafe(uiFile, uiIgnored);
			if (uiNode && uiNode.IsMap() && uiNode["windows"] && uiNode["windows"].IsSequence())
			{
				for (const auto& wNode : uiNode["windows"])
				{
					if (!wNode.IsMap() || !wNode["tag"]) { continue; }
					const QString tag = nodeToQString(wNode["tag"]);
					if (tag == QStringLiteral("trackcontainer"))
					{
						yamlToXmlElement(wNode, res.projectRoot, uiFile, dataFile, tc, uiIgnored);
					}
					else
					{
						QDomElement wEl = dataFile.createElement(tag);
						yamlToXmlElement(wNode, res.projectRoot, uiFile, dataFile, wEl, uiIgnored);
						content.appendChild(wEl);
					}
				}
			}
		}
	}

	QString xmlOut;
	QTextStream ts(&xmlOut);
	dataFile.write(ts);
	res.compiledXml = xmlOut.toUtf8();
	res.ok = !res.hasErrors();
	return res;
}

std::unique_ptr<DataFile> ProjectYamlFormat::loadAsDataFile(const QString& projectPath,
	std::vector<YamlDiagnostic>* outDiagnostics, bool includeUiState)
{
	YamlCompileResult compiled = compileProject(projectPath, includeUiState);
	if (outDiagnostics) { *outDiagnostics = compiled.diagnostics; }
	if (!compiled.ok) { return nullptr; }
	return std::make_unique<DataFile>(compiled.compiledXml);
}

bool ProjectYamlFormat::writeUiStateFile(const QString& projectDir, const QDomDocument& doc, QString* errorOut)
{
	YAML::Node uiRoot(YAML::NodeType::Map);
	YAML::Node windows(YAML::NodeType::Sequence);
	int blobCounter = 0;

	const QDomElement song = doc.documentElement().firstChildElement(QStringLiteral("song"));
	if (!song.isNull())
	{
		for (const char* uiTag : {"controllerrackview", "pianoroll", "automationeditor", "projectnotes", "timeline"})
		{
			const QDomElement el = song.firstChildElement(QString::fromLatin1(uiTag));
			if (!el.isNull())
			{
				YAML::Node w = xmlElementToYaml(el, projectDir, QStringLiteral("ui"), blobCounter);
				w["tag"] = uiTag;
				windows.push_back(w);
			}
		}

		// Store trackcontainer window geometry separately from musical content
		const QDomElement tc = song.firstChildElement(QStringLiteral("trackcontainer"));
		if (!tc.isNull())
		{
			YAML::Node geom(YAML::NodeType::Map);
			geom["tag"] = "trackcontainer";
			YAML::Node attrs(YAML::NodeType::Map);
			for (const char* attr : {"x", "y", "width", "height", "visible", "maximized", "minimized"})
			{
				const QString key = QString::fromLatin1(attr);
				if (tc.hasAttribute(key)) { attrs[attr] = scalarFromAttr(tc.attribute(key)); }
			}
			if (attrs.size() > 0)
			{
				geom["attrs"] = attrs;
				windows.push_back(geom);
			}
		}
	}

	uiRoot["windows"] = windows;
	return writeTextFileAtomic(QDir(projectDir).filePath(QString::fromLatin1(UiStateFileName)),
		emitYaml(uiRoot), errorOut);
}

bool ProjectYamlFormat::writeProjectFromDataFile(const DataFile& dataFile, const QString& projectDir,
	QString* errorOut, bool writeUiState)
{
	QDir rootDir(projectDir);
	if (!rootDir.mkpath(QStringLiteral("."))
		|| !rootDir.mkpath(QStringLiteral("mixer"))
		|| !rootDir.mkpath(QStringLiteral("tracks"))
		|| !rootDir.mkpath(QStringLiteral("presets"))
		|| !rootDir.mkpath(QStringLiteral("samples"))
		|| !rootDir.mkpath(QStringLiteral("blobs")))
	{
		if (errorOut) { *errorOut = QStringLiteral("Failed to create project directories in ") + projectDir; }
		return false;
	}

	const QDomElement rootEl = dataFile.documentElement();
	const QDomElement head = rootEl.firstChildElement(QStringLiteral("head"));
	const QDomElement song = rootEl.firstChildElement(QStringLiteral("song"));
	if (head.isNull() || song.isNull())
	{
		if (errorOut) { *errorOut = QStringLiteral("Invalid LMMS song DataFile (missing head or song element)"); }
		return false;
	}

	const int tsNum = head.attribute(QStringLiteral("timesig_numerator"), QStringLiteral("4")).toInt();
	const int tsDen = head.attribute(QStringLiteral("timesig_denominator"), QStringLiteral("4")).toInt();
	const TimeSig sig(tsNum > 0 ? tsNum : 4, tsDen > 0 ? tsDen : 4);

	std::map<QString, QString> idToSemantic;
	collectSemanticIds(song, QString(), idToSemantic);

	std::set<QString> automatedIds;
	{
		const QDomNodeList objs = dataFile.elementsByTagName(QStringLiteral("object"));
		for (int i = 0; i < objs.count(); ++i)
		{
			const QString oid = objs.at(i).toElement().attribute(QStringLiteral("id"));
			if (!oid.isEmpty()) { automatedIds.insert(oid); }
		}
	}

	int blobCounter = 0;

	// 1. Write mixer channels
	const QDomElement mixerEl = song.firstChildElement(QStringLiteral("mixer"));
	if (!mixerEl.isNull())
	{
		for (QDomElement ch = mixerEl.firstChildElement(QStringLiteral("mixerchannel"));
			!ch.isNull();
			ch = ch.nextSiblingElement(QStringLiteral("mixerchannel")))
		{
			const int num = ch.attribute(QStringLiteral("num"), QStringLiteral("0")).toInt();
			const QString name = ch.attribute(QStringLiteral("name"), QStringLiteral("Channel %1").arg(num));
			const QString slug = QStringLiteral("%1_%2")
				.arg(num, 2, 10, QLatin1Char('0'))
				.arg(MusicalNotation::slugify(name, QStringLiteral("channel")));

			YAML::Node chNode(YAML::NodeType::Map);
			chNode["index"] = num;
			chNode["name"] = u8str(name);
			chNode["volume"] = ch.attribute(QStringLiteral("volume"), QStringLiteral("1")).toDouble();
			if (ch.attribute(QStringLiteral("muted"), QStringLiteral("0")) == QStringLiteral("1"))
			{
				chNode["muted"] = true;
			}
			if (ch.attribute(QStringLiteral("soloed"), QStringLiteral("0")) == QStringLiteral("1"))
			{
				chNode["soloed"] = true;
			}
			if (ch.hasAttribute(QStringLiteral("color")))
			{
				chNode["color"] = u8str(ch.attribute(QStringLiteral("color")));
			}

			if (const QDomElement fx = ch.firstChildElement(QStringLiteral("fxchain")); !fx.isNull())
			{
				if (fx.attribute(QStringLiteral("numofeffects"), QStringLiteral("0")).toInt() > 0)
				{
					chNode["fx_chain"] = fxChainToYaml(fx, projectDir, slug, blobCounter, &automatedIds);
				}
			}

			YAML::Node sends(YAML::NodeType::Sequence);
			for (QDomElement s = ch.firstChildElement(QStringLiteral("send"));
				!s.isNull();
				s = s.nextSiblingElement(QStringLiteral("send")))
			{
				YAML::Node sNode(YAML::NodeType::Map);
				sNode["channel"] = s.attribute(QStringLiteral("channel"), QStringLiteral("0")).toInt();
				sNode["amount"] = s.attribute(QStringLiteral("amount"), QStringLiteral("1")).toDouble();
				sends.push_back(sNode);
			}
			if (sends.size() > 0) { chNode["sends"] = sends; }

			if (!writeTextFileAtomic(rootDir.filePath(QStringLiteral("mixer/%1.yaml").arg(slug)),
				emitYaml(chNode), errorOut))
			{
				return false;
			}
		}
	}

	// 2. Write tracks & clips
	YAML::Node trackOrder(YAML::NodeType::Sequence);
	const QDomElement tc = song.firstChildElement(QStringLiteral("trackcontainer"));
	int trackNum = 0;
	std::set<QString> usedSlugs;

	for (QDomElement track = tc.firstChildElement(QStringLiteral("track"));
		!track.isNull();
		track = track.nextSiblingElement(QStringLiteral("track")))
	{
		++trackNum;
		const int typeCode = track.attribute(QStringLiteral("type"), QStringLiteral("0")).toInt();
		const QString typeStr = trackTypeToString(typeCode);
		const QString trackName = track.attribute(QStringLiteral("name"), QStringLiteral("Track %1").arg(trackNum));

		QString slug = QStringLiteral("%1_%2")
			.arg(trackNum, 2, 10, QLatin1Char('0'))
			.arg(MusicalNotation::slugify(trackName, typeStr));
		int dedup = 2;
		while (usedSlugs.count(slug) > 0)
		{
			slug = QStringLiteral("%1_%2_%3")
				.arg(trackNum, 2, 10, QLatin1Char('0'))
				.arg(MusicalNotation::slugify(trackName, typeStr))
				.arg(dedup++);
		}
		usedSlugs.insert(slug);
		trackOrder.push_back(u8str(slug));

		const QString trackDirPath = rootDir.filePath(QStringLiteral("tracks/") + slug);
		QDir().mkpath(QDir(trackDirPath).filePath(QStringLiteral("clips")));

		YAML::Node tNode(YAML::NodeType::Map);
		tNode["name"] = u8str(trackName);
		tNode["type"] = u8str(typeStr);
		if (track.attribute(QStringLiteral("muted"), QStringLiteral("0")) == QStringLiteral("1"))
		{
			tNode["muted"] = true;
		}
		if (track.attribute(QStringLiteral("solo"), QStringLiteral("0")) == QStringLiteral("1"))
		{
			tNode["solo"] = true;
		}
		if (track.hasAttribute(QStringLiteral("color")))
		{
			tNode["color"] = u8str(track.attribute(QStringLiteral("color")));
		}

		if (typeCode == 0)
		{
			const QDomElement it = track.firstChildElement(QStringLiteral("instrumenttrack"));
			if (!it.isNull())
			{
				tNode["vol"] = it.attribute(QStringLiteral("vol"), QStringLiteral("100")).toDouble();
				const double pan = it.attribute(QStringLiteral("pan"), QStringLiteral("0")).toDouble();
				if (pan != 0.0) { tNode["pan"] = pan; }
				const double pitch = it.attribute(QStringLiteral("pitch"), QStringLiteral("0")).toDouble();
				if (pitch != 0.0) { tNode["pitch"] = pitch; }
				const int pr = it.attribute(QStringLiteral("pitchrange"), QStringLiteral("1")).toInt();
				if (pr != 1) { tNode["pitch_range"] = pr; }
				const int mch = it.attribute(QStringLiteral("mixch"), QStringLiteral("0")).toInt();
				if (mch != 0) { tNode["mixer_channel"] = mch; }
				const int bn = it.attribute(QStringLiteral("basenote"), QStringLiteral("57")).toInt();
				if (bn != 57) { tNode["base_note"] = u8str(MusicalNotation::formatNote(bn)); }
				if (it.attribute(QStringLiteral("usemasterpitch"), QStringLiteral("1")) == QStringLiteral("0"))
				{
					tNode["use_master_pitch"] = false;
				}

				const QDomElement inst = it.firstChildElement(QStringLiteral("instrument"));
				if (!inst.isNull())
				{
					const QString instName = inst.attribute(QStringLiteral("name"));
					tNode["instrument"] = u8str(instName);
					const QDomElement body = inst.firstChildElement(instName);
					if (!body.isNull())
					{
						// Simple flat attributes -> clean `params:` map; nested subtrees -> `instrument_raw:`
						if (body.firstChildElement().isNull())
						{
							YAML::Node params(YAML::NodeType::Map);
							const auto attrs = body.attributes();
							QStringList keys;
							for (int i = 0; i < attrs.count(); ++i) { keys.append(attrs.item(i).nodeName()); }
							keys.sort();
							for (const QString& k : keys)
							{
								const QString v = body.attribute(k);
								if (v.size() > BlobThresholdChars)
								{
									const QString relBlob = QStringLiteral("blobs/%1_%2_%3.blob")
										.arg(slug, MusicalNotation::slugify(k, QStringLiteral("data")))
										.arg(++blobCounter);
									writeTextFileAtomic(rootDir.filePath(relBlob), v);
									YAML::Node ref(YAML::NodeType::Map);
									ref["blob"] = u8str(relBlob);
									params[u8str(k)] = ref;
								}
								else
								{
									params[u8str(k)] = scalarFromAttr(v);
								}
							}
							if (params.size() > 0) { tNode["params"] = params; }
						}
						else
						{
							tNode["instrument_raw"] = xmlElementToYaml(body, projectDir, slug, blobCounter);
						}
					}
				}

				if (const QDomElement eldata = it.firstChildElement(QStringLiteral("eldata"));
					!eldata.isNull() && !isDefaultEldata(eldata))
				{
					tNode["eldata"] = xmlElementToYaml(eldata, projectDir, slug + QStringLiteral("_el"), blobCounter);
				}
				if (const QDomElement arp = it.firstChildElement(QStringLiteral("arpeggiator"));
					!arp.isNull() && arp.attribute(QStringLiteral("arp-enabled"), QStringLiteral("0")) == QStringLiteral("1"))
				{
					tNode["arpeggiator"] = xmlElementToYaml(arp, projectDir, slug + QStringLiteral("_arp"), blobCounter);
				}
				if (const QDomElement chord = it.firstChildElement(QStringLiteral("chordcreator"));
					!chord.isNull()
					&& chord.attribute(QStringLiteral("chord-enabled"), QStringLiteral("0")) == QStringLiteral("1"))
				{
					tNode["chordcreator"] = xmlElementToYaml(
						chord, projectDir, slug + QStringLiteral("_chord"), blobCounter);
				}
				if (const QDomElement fx = it.firstChildElement(QStringLiteral("fxchain"));
					!fx.isNull() && fx.attribute(QStringLiteral("numofeffects"), QStringLiteral("0")).toInt() > 0)
				{
					tNode["fx_chain"] = fxChainToYaml(fx, projectDir, slug, blobCounter, &automatedIds);
				}
			}
		}
		else if (typeCode == 2)
		{
			const QDomElement st = track.firstChildElement(QStringLiteral("sampletrack"));
			if (!st.isNull())
			{
				tNode["vol"] = st.attribute(QStringLiteral("vol"), QStringLiteral("100")).toDouble();
				tNode["pan"] = st.attribute(QStringLiteral("pan"), QStringLiteral("0")).toDouble();
				tNode["mixer_channel"] = st.attribute(QStringLiteral("mixch"), QStringLiteral("0")).toInt();
				if (const QDomElement fx = st.firstChildElement(QStringLiteral("fxchain"));
					!fx.isNull() && fx.attribute(QStringLiteral("numofeffects"), QStringLiteral("0")).toInt() > 0)
				{
					tNode["fx_chain"] = fxChainToYaml(fx, projectDir, slug, blobCounter, &automatedIds);
				}
			}
		}
		else if (typeCode == 1)
		{
			const QDomElement pt = track.firstChildElement(QStringLiteral("patterntrack"));
			if (!pt.isNull())
			{
				const QDomElement innerTc = pt.firstChildElement(QStringLiteral("trackcontainer"));
				if (!innerTc.isNull())
				{
					tNode["pattern_store_raw"] = xmlElementToYaml(
						innerTc, projectDir, slug + QStringLiteral("_pat"), blobCounter);
				}
			}
		}

		if (!writeTextFileAtomic(QDir(trackDirPath).filePath(QStringLiteral("track.yaml")), emitYaml(tNode), errorOut))
		{
			return false;
		}

		// Write clips for this track
		int clipNum = 0;
		for (QDomElement child = track.firstChildElement(); !child.isNull(); child = child.nextSiblingElement())
		{
			const QString tag = child.tagName();
			if (tag != QStringLiteral("midiclip") && tag != QStringLiteral("pattern")
				&& tag != QStringLiteral("automationclip") && tag != QStringLiteral("sampleclip")
				&& tag != QStringLiteral("patternclip") && tag != QStringLiteral("bbtco"))
			{
				continue;
			}
			++clipNum;
			const QString cName = child.attribute(QStringLiteral("name"), QStringLiteral("clip_%1").arg(clipNum));
			const QString clipFileName = QStringLiteral("%1_%2.yaml")
				.arg(clipNum, 2, 10, QLatin1Char('0'))
				.arg(MusicalNotation::slugify(cName, QStringLiteral("clip")));
			const YAML::Node cYaml = clipDomToYaml(child, sig, idToSemantic);
			if (!writeTextFileAtomic(QDir(trackDirPath).filePath(QStringLiteral("clips/") + clipFileName),
				emitYaml(cYaml), errorOut))
			{
				return false;
			}
		}
	}

	// 3. Write root project.yaml
	YAML::Node projectNode(YAML::NodeType::Map);
	projectNode["format_version"] = 1;
	projectNode["name"] = u8str(QFileInfo(projectDir).fileName());
	projectNode["bpm"] = head.attribute(QStringLiteral("bpm"), QStringLiteral("120")).toDouble();
	projectNode["time_signature"] = u8str(QStringLiteral("%1/%2").arg(sig.numerator()).arg(sig.denominator()));
	projectNode["master_volume"] = head.attribute(QStringLiteral("mastervol"), QStringLiteral("100")).toDouble();
	const int mp = head.attribute(QStringLiteral("masterpitch"), QStringLiteral("0")).toInt();
	if (mp != 0) { projectNode["master_pitch"] = mp; }
	projectNode["tracks"] = trackOrder;

	for (const char* extra : {"controllers", "scales", "keymaps"})
	{
		const QDomElement extraEl = song.firstChildElement(QString::fromLatin1(extra));
		if (!extraEl.isNull() && !extraEl.firstChildElement().isNull())
		{
			projectNode[extra] = xmlElementToYaml(extraEl, projectDir, QString::fromLatin1(extra), blobCounter);
		}
	}

	if (!writeTextFileAtomic(rootDir.filePath(QString::fromLatin1(RootManifestName)), emitYaml(projectNode), errorOut))
	{
		return false;
	}

	if (writeUiState)
	{
		writeUiStateFile(projectDir, dataFile, errorOut);
	}

	return true;
}

bool ProjectYamlFormat::importModernLmmsProject(const QString& lmmsFilePath, const QString& targetDir,
	QString* errorOut)
{
	if (!QFileInfo::exists(lmmsFilePath))
	{
		if (errorOut) { *errorOut = QStringLiteral("Input LMMS project does not exist: ") + lmmsFilePath; }
		return false;
	}

	DataFile dataFile(lmmsFilePath);
	const QDomElement root = dataFile.documentElement();
	if (root.isNull() || dataFile.head().isNull())
	{
		if (errorOut) { *errorOut = QStringLiteral("Failed to parse LMMS project file: ") + lmmsFilePath; }
		return false;
	}

	// Enforce modern LMMS projects only (1.2.0+ or numeric file version >= 15).
	// Use originalCreatorVersion()/originalFileVersion() captured prior to DataFile::upgrade(),
	// because upgrade() overwrites creatorversion with the current Codepositor build version.
	const QString creatorVerStr = dataFile.originalCreatorVersion();
	const unsigned int origFileVer = dataFile.originalFileVersion();
	if (!creatorVerStr.isEmpty() && origFileVer < 15)
	{
		const ProjectVersion creatorVer(creatorVerStr);
		if (creatorVer < ProjectVersion("1.2.0"))
		{
			if (errorOut)
			{
				*errorOut = QStringLiteral(
					"Legacy LMMS project (%1) is not supported. Codepositor imports modern LMMS 1.2+ projects only.")
					.arg(creatorVerStr);
			}
			return false;
		}
	}

	if (!writeProjectFromDataFile(dataFile, targetDir, errorOut, true))
	{
		return false;
	}

	const QDir dir(targetDir);
	if (!QFileInfo::exists(dir.filePath(QStringLiteral(".gitignore"))))
	{
		writeTextFileAtomic(dir.filePath(QStringLiteral(".gitignore")), defaultGitignore());
	}
	if (!QFileInfo::exists(dir.filePath(QStringLiteral("SKILL.md"))))
	{
		writeTextFileAtomic(dir.filePath(QStringLiteral("SKILL.md")), defaultAgentSkillText());
	}
	return true;
}

bool ProjectYamlFormat::writeMidiClipYaml(const QString& clipFilePath, const QString& clipName,
	const std::vector<ImportedMidiNote>& notes, const TimeSig& sig, QString* errorOut)
{
	YAML::Node clip(YAML::NodeType::Map);
	clip["name"] = u8str(clipName);
	clip["kind"] = "midi";
	clip["position"] = "1:1";

	tick_t maxEnd = DefaultTicksPerBar;
	YAML::Node noteSeq(YAML::NodeType::Sequence);
	for (const auto& n : notes)
	{
		YAML::Node nNode(YAML::NodeType::Map);
		nNode["at"] = u8str(MusicalNotation::formatPosition(n.pos, sig));
		nNode["note"] = u8str(MusicalNotation::formatNote(n.key));
		nNode["len"] = u8str(MusicalNotation::formatDuration(n.len, sig));
		if (n.volume != 100) { nNode["vel"] = n.volume; }
		noteSeq.push_back(nNode);
		maxEnd = std::max(maxEnd, n.pos + n.len);
	}

	const tick_t barTicks = DefaultTicksPerBar;
	const tick_t alignedBars = ((maxEnd + barTicks - 1) / barTicks) * barTicks;
	clip["length"] = u8str(MusicalNotation::formatDuration(alignedBars, sig));
	clip["notes"] = noteSeq;

	return writeTextFileAtomic(clipFilePath, emitYaml(clip), errorOut);
}

bool ProjectYamlFormat::scaffoldProject(const QString& projectDir, const QString& projectName,
	const QString& /*templateName*/, QString* errorOut)
{
	QDir dir(projectDir);
	if (!dir.mkpath(QStringLiteral("mixer"))
		|| !dir.mkpath(QStringLiteral("tracks/01_synth/clips"))
		|| !dir.mkpath(QStringLiteral("presets"))
		|| !dir.mkpath(QStringLiteral("samples"))
		|| !dir.mkpath(QStringLiteral("blobs")))
	{
		if (errorOut) { *errorOut = QStringLiteral("Failed to create project directory tree: ") + projectDir; }
		return false;
	}

	const QString displayName = projectName.isEmpty() ? QFileInfo(projectDir).fileName() : projectName;

	YAML::Node root(YAML::NodeType::Map);
	root["format_version"] = 1;
	root["name"] = u8str(displayName);
	root["bpm"] = 120;
	root["time_signature"] = "4/4";
	root["key"] = "C minor";
	root["master_volume"] = 100;
	YAML::Node tracks(YAML::NodeType::Sequence);
	tracks.push_back("01_synth");
	root["tracks"] = tracks;

	YAML::Node master(YAML::NodeType::Map);
	master["index"] = 0;
	master["name"] = "Master";
	master["volume"] = 1.0;

	YAML::Node track(YAML::NodeType::Map);
	track["name"] = "Lead Synth";
	track["type"] = "instrument";
	track["instrument"] = "tripleoscillator";
	track["vol"] = 65;
	track["mixer_channel"] = 0;
	YAML::Node params(YAML::NodeType::Map);
	params["wavetype0"] = 2;
	params["vol0"] = 50;
	params["wavetype1"] = 2;
	params["vol1"] = 35;
	params["coarse1"] = -12;
	params["vol2"] = 0;
	track["params"] = params;

	YAML::Node clip(YAML::NodeType::Map);
	clip["name"] = "Intro";
	clip["kind"] = "midi";
	clip["position"] = "1:1";
	clip["length"] = "2b";
	YAML::Node notes(YAML::NodeType::Sequence);
	for (const auto& [at, pitch, dur] : std::vector<std::tuple<const char*, const char*, const char*>>{
		{"1:1", "C4", "1/4"},
		{"1:2", "Eb4", "1/4"},
		{"1:3", "G4", "1/4"},
		{"1:4", "Bb4", "1/4"},
		{"2:1", "C5", "1/2"},
		{"2:3", "G4", "1/2"}})
	{
		YAML::Node n(YAML::NodeType::Map);
		n["at"] = at;
		n["note"] = pitch;
		n["len"] = dur;
		n["vel"] = 100;
		notes.push_back(n);
	}
	clip["notes"] = notes;

	if (!writeTextFileAtomic(dir.filePath(QString::fromLatin1(RootManifestName)), emitYaml(root), errorOut))
	{
		return false;
	}
	if (!writeTextFileAtomic(dir.filePath(QStringLiteral("mixer/00_master.yaml")), emitYaml(master), errorOut))
	{
		return false;
	}
	if (!writeTextFileAtomic(dir.filePath(QStringLiteral("tracks/01_synth/track.yaml")), emitYaml(track), errorOut))
	{
		return false;
	}
	if (!writeTextFileAtomic(dir.filePath(QStringLiteral("tracks/01_synth/clips/01_intro.yaml")),
		emitYaml(clip), errorOut))
	{
		return false;
	}
	if (!writeTextFileAtomic(dir.filePath(QStringLiteral(".gitignore")), defaultGitignore(), errorOut))
	{
		return false;
	}

	return writeTextFileAtomic(dir.filePath(QStringLiteral("SKILL.md")), defaultAgentSkillText(), errorOut);
}

bool ProjectYamlFormat::savePresetFromTrack(const QString& projectDir, const QString& trackSlug,
	const QString& presetName, bool installGlobal, QString* outPresetPath, QString* errorOut)
{
	const QString root = resolveProjectRoot(projectDir);
	const QString trackFile = QDir(root).filePath(QStringLiteral("tracks/%1/track.yaml").arg(trackSlug));
	if (!QFileInfo::exists(trackFile))
	{
		if (errorOut) { *errorOut = QStringLiteral("Track not found: tracks/%1/track.yaml").arg(trackSlug); }
		return false;
	}

	std::vector<YamlDiagnostic> diags;
	const YAML::Node trackNode = loadYamlSafe(trackFile, diags);
	if (!trackNode || !trackNode.IsMap() || !trackNode["instrument"])
	{
		if (errorOut) { *errorOut = QStringLiteral("Track '%1' is not an instrument track").arg(trackSlug); }
		return false;
	}

	YAML::Node preset(YAML::NodeType::Map);
	preset["name"] = u8str(presetName);
	preset["instrument"] = trackNode["instrument"];
	for (const char* key : {"vol", "pan", "pitch", "pitch_range", "base_note", "use_master_pitch",
		"params", "instrument_raw", "eldata", "arpeggiator", "chordcreator", "midiport", "fx_chain"})
	{
		if (trackNode[key]) { preset[key] = trackNode[key]; }
	}

	const QString slug = MusicalNotation::slugify(presetName, QStringLiteral("preset"));
	const QString destDir = installGlobal ? globalPresetsDir() : QDir(root).filePath(QStringLiteral("presets"));
	const QString destPath = QDir(destDir).filePath(slug + QStringLiteral(".preset.yaml"));
	if (!writeTextFileAtomic(destPath, emitYaml(preset), errorOut))
	{
		return false;
	}
	if (outPresetPath) { *outPresetPath = destPath; }
	return true;
}

bool ProjectYamlFormat::installPresetGlobally(const QString& presetFilePath, QString* outInstalledPath,
	QString* errorOut)
{
	const QFileInfo fi(presetFilePath);
	if (!fi.exists() || !fi.isFile())
	{
		if (errorOut) { *errorOut = QStringLiteral("Preset file does not exist: ") + presetFilePath; }
		return false;
	}

	QFile in(fi.absoluteFilePath());
	if (!in.open(QIODevice::ReadOnly))
	{
		if (errorOut) { *errorOut = QStringLiteral("Could not read preset file: ") + presetFilePath; }
		return false;
	}

	const QString destPath = QDir(globalPresetsDir()).filePath(fi.fileName());
	if (!writeTextFileAtomic(destPath, QString::fromUtf8(in.readAll()), errorOut))
	{
		return false;
	}
	if (outInstalledPath) { *outInstalledPath = destPath; }
	return true;
}

ProjectSummary ProjectYamlFormat::inspectProject(const QString& projectPath)
{
	ProjectSummary summary;
	summary.projectRoot = resolveProjectRoot(projectPath);

	const YamlCompileResult compiled = compileProject(summary.projectRoot, false);
	summary.diagnostics = compiled.diagnostics;
	summary.name = compiled.projectName;
	summary.bpm = compiled.bpm;
	summary.timeSigNum = compiled.timeSigNum;
	summary.timeSigDen = compiled.timeSigDen;
	summary.keySignature = compiled.keySignature;
	summary.ok = compiled.ok;

	if (!compiled.ok) { return summary; }

	QDomDocument doc;
	if (!doc.setContent(compiled.compiledXml)) { return summary; }

	const QDomElement root = doc.documentElement();
	const QDomElement head = root.firstChildElement(QStringLiteral("head"));
	const QDomElement song = root.firstChildElement(QStringLiteral("song"));
	summary.masterVolume = head.attribute(QStringLiteral("mastervol"), QStringLiteral("100")).toFloat();
	summary.masterPitch = head.attribute(QStringLiteral("masterpitch"), QStringLiteral("0")).toInt();

	// Mixer summary
	const QDomElement mixerEl = song.firstChildElement(QStringLiteral("mixer"));
	for (QDomElement ch = mixerEl.firstChildElement(QStringLiteral("mixerchannel"));
		!ch.isNull();
		ch = ch.nextSiblingElement(QStringLiteral("mixerchannel")))
	{
		MixerChannelSummary ms;
		ms.index = ch.attribute(QStringLiteral("num")).toInt();
		ms.name = ch.attribute(QStringLiteral("name"));
		ms.slug = MusicalNotation::slugify(ms.name, QStringLiteral("channel"));
		ms.volume = ch.attribute(QStringLiteral("volume"), QStringLiteral("1")).toFloat();
		ms.muted = (ch.attribute(QStringLiteral("muted"), QStringLiteral("0")) == QStringLiteral("1"));
		const QDomElement fx = ch.firstChildElement(QStringLiteral("fxchain"));
		for (QDomElement eff = fx.firstChildElement(QStringLiteral("effect"));
			!eff.isNull();
			eff = eff.nextSiblingElement(QStringLiteral("effect")))
		{
			ms.effects.append(eff.attribute(QStringLiteral("name")));
		}
		summary.mixerChannels.push_back(ms);
	}

	// Tracks summary
	tick_t maxTick = 0;
	const QStringList& trackSlugs = compiled.trackSlugs;
	const QDomElement tc = song.firstChildElement(QStringLiteral("trackcontainer"));
	int idx = 0;
	for (QDomElement tr = tc.firstChildElement(QStringLiteral("track"));
		!tr.isNull();
		tr = tr.nextSiblingElement(QStringLiteral("track")), ++idx)
	{
		TrackSummary ts;
		ts.name = tr.attribute(QStringLiteral("name"));
		ts.slug = idx < trackSlugs.size() ? trackSlugs[idx] : MusicalNotation::slugify(ts.name);
		ts.type = trackTypeToString(tr.attribute(QStringLiteral("type"), QStringLiteral("0")).toInt());
		ts.muted = (tr.attribute(QStringLiteral("muted"), QStringLiteral("0")) == QStringLiteral("1"));
		ts.solo = (tr.attribute(QStringLiteral("solo"), QStringLiteral("0")) == QStringLiteral("1"));

		if (const QDomElement it = tr.firstChildElement(QStringLiteral("instrumenttrack")); !it.isNull())
		{
			ts.mixerChannel = it.attribute(QStringLiteral("mixch"), QStringLiteral("0")).toInt();
			ts.instrument = it.firstChildElement(QStringLiteral("instrument")).attribute(QStringLiteral("name"));
		}

		for (QDomElement clip = tr.firstChildElement(); !clip.isNull(); clip = clip.nextSiblingElement())
		{
			const QString tag = clip.tagName();
			if (tag == QStringLiteral("midiclip") || tag == QStringLiteral("automationclip")
				|| tag == QStringLiteral("sampleclip") || tag == QStringLiteral("patternclip"))
			{
				const tick_t endTick = clip.attribute(QStringLiteral("pos")).toInt()
					+ clip.attribute(QStringLiteral("len")).toInt();
				maxTick = std::max(maxTick, endTick);
				ts.clipFiles.append(clip.attribute(QStringLiteral("name")));
				ts.noteCount += clip.elementsByTagName(QStringLiteral("note")).count();
			}
		}
		summary.tracks.push_back(ts);
	}

	const tick_t barTicks = DefaultTicksPerBar;
	summary.lengthBars = static_cast<int>((maxTick + barTicks - 1) / barTicks);

	const QDir samplesDir(QDir(summary.projectRoot).filePath(QStringLiteral("samples")));
	if (samplesDir.exists())
	{
		summary.localSamples = samplesDir.entryList(QDir::Files, QDir::Name);
	}
	const QDir presetsDir(QDir(summary.projectRoot).filePath(QStringLiteral("presets")));
	if (presetsDir.exists())
	{
		summary.localPresets = presetsDir.entryList({QStringLiteral("*.preset.yaml")}, QDir::Files, QDir::Name);
	}

	return summary;
}

QString ProjectYamlFormat::defaultAgentSkillText()
{
	QFile bundledSkill(QStringLiteral("data:/agent/SKILL.md"));
	if (bundledSkill.open(QIODevice::ReadOnly | QIODevice::Text))
	{
		return QString::fromUtf8(bundledSkill.readAll());
	}
	return defaultSkillMd();
}

bool ProjectYamlFormat::applyGrooveToClipFile(const QString& clipFilePath, double swing, double humanizeTimingMs,
	int humanizeVel, double bpm, const QString& swingGrid, unsigned int seed, int* notesModifiedOut,
	QString* errorOut)
{
	if (!QFileInfo::exists(clipFilePath))
	{
		if (errorOut) { *errorOut = QStringLiteral("Clip file does not exist: ") + clipFilePath; }
		return false;
	}

	std::vector<YamlDiagnostic> diags;
	YAML::Node clip = loadYamlSafe(clipFilePath, diags);
	if (!clip || !clip.IsMap())
	{
		if (errorOut)
		{
			*errorOut = diags.empty() ? QStringLiteral("Clip file is not a valid YAML mapping") : diags[0].message;
		}
		return false;
	}

	YAML::Node notes = clip["notes"];
	if (!notes || !notes.IsSequence())
	{
		if (errorOut) { *errorOut = QStringLiteral("Clip file has no 'notes' sequence"); }
		return false;
	}

	const TimeSig sig(4, 4);
	const tick_t gridTicks = MusicalNotation::parseDuration(
		swingGrid.isEmpty() ? QStringLiteral("1/8") : swingGrid, sig).value_or(24);
	const double effBpm = bpm > 10.0 ? bpm : 120.0;
	const double ticksPerMs = (effBpm / 60000.0) * (DefaultTicksPerBar / 4.0);
	const double maxTimingTicks = std::max(0.0, humanizeTimingMs * ticksPerMs);
	uint32_t rng = seed ? seed : static_cast<uint32_t>(qHash(clipFilePath) ^ 0xA5A55A5Au);

	int modified = 0;
	for (std::size_t idx = 0; idx < notes.size(); ++idx)
	{
		YAML::Node n = notes[idx];
		if (!n.IsMap()) { continue; }
		const auto posOpt = MusicalNotation::parsePosition(nodeToQString(n["at"], QStringLiteral("1:1")), sig);
		if (!posOpt.has_value()) { continue; }

		tick_t newPos = applySwingToTick(*posOpt, swing, gridTicks);
		if (maxTimingTicks > 0.0)
		{
			newPos = std::max<tick_t>(0,
				newPos + static_cast<tick_t>(std::llround(grooveRandSigned(rng) * maxTimingTicks)));
		}

		bool changed = (newPos != *posOpt);
		if (newPos != *posOpt)
		{
			n["at"] = u8str(MusicalNotation::formatPosition(newPos, sig));
		}

		if (humanizeVel > 0)
		{
			const int oldVel = n["vel"] ? n["vel"].as<int>(100) : 100;
			const int delta = static_cast<int>(std::llround(grooveRandSigned(rng) * humanizeVel));
			const int newVel = std::clamp(oldVel + delta, 1, 200);
			if (newVel != oldVel)
			{
				n["vel"] = newVel;
				changed = true;
			}
		}
		if (changed) { ++modified; }
	}

	if (notesModifiedOut) { *notesModifiedOut = modified; }
	return writeTextFileAtomic(clipFilePath, emitYaml(clip), errorOut);
}

} // namespace lmms
