#include "DicomText.h"

#include <dcmtk/config/osconfig.h>
#include <dcmtk/dcmdata/dcspchrs.h>

#include <gdcmByteValue.h>
#include <gdcmDataSet.h>
#include <gdcmDict.h>
#include <gdcmDicts.h>
#include <gdcmGlobal.h>

#include <algorithm>

namespace
{
constexpr char kUnicode[] = "ISO_IR 192";

bool plain(const QByteArray &bytes)
{
    return std::all_of(bytes.begin(), bytes.end(), [](char c) { return static_cast<unsigned char>(c) < 0x80 && c != '\x1b'; });
}

QByteArray trimmed(QByteArray bytes)
{
    while (bytes.endsWith('\0') || bytes.endsWith(' '))
        bytes.chop(1);
    return bytes;
}
} // namespace

QString DicomText::decode(QByteArray bytes, const QByteArray &characterSet)
{
    bytes = trimmed(bytes);
    if (plain(bytes))
        return QString::fromLatin1(bytes).trimmed();
    if (!characterSet.isEmpty() && characterSet != kUnicode) {
        DcmSpecificCharacterSet converter;
        OFString utf8;
        // '^' and '=' start a new part of a name, '\\' a new value.
        if (converter.selectCharacterSet(characterSet.constData()).good()
            && converter.convertString(bytes.constData(), size_t(bytes.size()), utf8, "\\^=").good())
            return QString::fromUtf8(utf8.c_str(), qsizetype(utf8.length())).trimmed();
    }
    const QString text = QString::fromUtf8(bytes);
    return (text.toUtf8() == bytes ? text : QString::fromLatin1(bytes)).trimmed();
}

bool DicomText::encode(const QString &text, const QByteArray &characterSet, QByteArray &bytes)
{
    bytes = text.toUtf8();
    if (plain(bytes) || characterSet == kUnicode)
        return true;
    DcmSpecificCharacterSet converter;
    OFString converted;
    if (converter.selectCharacterSet(kUnicode, characterSet.constData()).bad()
        || converter.convertString(bytes.constData(), size_t(bytes.size()), converted, "\\^=").bad())
        return false;
    bytes = QByteArray(converted.c_str(), qsizetype(converted.length()));
    return decode(bytes, characterSet) == text.trimmed();
}

QByteArray DicomText::characterSet(const gdcm::DataSet &dataset)
{
    const gdcm::Tag tag(0x0008, 0x0005);
    if (!dataset.FindDataElement(tag))
        return {};
    const gdcm::ByteValue *value = dataset.GetDataElement(tag).GetByteValue();
    return value && value->GetPointer() ? trimmed(QByteArray(value->GetPointer(), qsizetype(value->GetLength()))) : QByteArray();
}

QString DicomText::value(const gdcm::DataSet &dataset, const gdcm::Tag &tag)
{
    if (!dataset.FindDataElement(tag))
        return {};
    const gdcm::ByteValue *value = dataset.GetDataElement(tag).GetByteValue();
    if (!value || !value->GetPointer() || value->GetLength() == 0)
        return {};
    const QByteArray bytes(value->GetPointer(), qsizetype(value->GetLength()));
    return plain(bytes) ? decode(bytes, {}) : decode(bytes, characterSet(dataset));
}

bool DicomText::put(gdcm::DataSet &dataset, const gdcm::Tag &tag, const QString &text)
{
    const auto write = [&dataset](const gdcm::Tag &where, gdcm::VR vr, QByteArray bytes) {
        if (bytes.size() % 2)
            bytes += vr == gdcm::VR::UI ? '\0' : ' ';
        gdcm::DataElement element(where);
        element.SetVR(vr);
        element.SetByteValue(bytes.constData(), gdcm::VL(uint32_t(bytes.size())));
        dataset.Replace(element);
    };
    QByteArray set = characterSet(dataset);
    QByteArray bytes;
    if (set.isEmpty() && !plain(text.toUtf8())) {
        // The file has only plain letters so far, so it can name a wider set.
        set = kUnicode;
        write(gdcm::Tag(0x0008, 0x0005), gdcm::VR::CS, set);
    }
    if (!encode(text, set, bytes))
        return false;
    write(tag, gdcm::Global::GetInstance().GetDicts().GetDictEntry(tag).GetVR(), bytes);
    return true;
}
