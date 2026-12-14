// FCPXMLExporter.swift: a project's timeline as Final Cut Pro XML (FCPXML 1.10), which Final Cut Pro and DaVinci
// Resolve open. Ported line by line, so the files match the Mac's.
#pragma once
#include "model/Project.h"
#include <QString>

namespace er::FCPXMLExporter {
/// The setting that offers FCPXML in the Export sheet (Settings › General).
inline constexpr const char* enabledKey = "fcpxmlExportEnabled";
/// A complete FCPXML 1.10 document for `project`.
QString generate(const Project& project, const QString& title);
/// Writes it to `path` as UTF-8; false (with `error`) if it can't be written.
bool exportTo(const Project& project, const QString& title, const QString& path, QString* error = nullptr);
} // namespace er::FCPXMLExporter
