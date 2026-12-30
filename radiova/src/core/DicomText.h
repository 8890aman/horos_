#pragma once

#include <QByteArray>
#include <QString>

namespace gdcm
{
class DataSet;
class Tag;
}

// Text in DICOM files, in the character set each file names in (0008,0005).
namespace DicomText
{
// Unnamed or wrongly named character sets are read as UTF-8, or else Latin-1.
QString decode(QByteArray bytes, const QByteArray &characterSet);
// False when the character set has no such letters.
bool encode(const QString &text, const QByteArray &characterSet, QByteArray &bytes);

QByteArray characterSet(const gdcm::DataSet &dataset);
QString value(const gdcm::DataSet &dataset, const gdcm::Tag &tag);
// Replaces a text or number tag and keeps the file's character set.
bool put(gdcm::DataSet &dataset, const gdcm::Tag &tag, const QString &text);
} // namespace DicomText
