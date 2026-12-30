#pragma once

#include <gdcmImageChangeTransferSyntax.h>
#include <gdcmImageReader.h>
#include <gdcmImageWriter.h>

#include <QDir>
#include <QFileInfo>
#include <QString>

// Lossless changes of how a file's pixels are encoded. The pixel values are
// the same before and after.
namespace DicomTranscode
{
// Writes a copy of the image into `directory` with the given transfer syntax
// and returns its path. Returns an empty string if the file is not an image,
// is already encoded that way (compressed or not), or could not be converted.
inline QString copy(const QString &filePath, const QString &directory, gdcm::TransferSyntax::TSType syntax)
{
    gdcm::ImageReader reader;
    reader.SetFileName(filePath.toUtf8().constData());
    const bool compress = gdcm::TransferSyntax(syntax).IsEncapsulated();
    if (!reader.Read() || reader.GetImage().GetTransferSyntax().IsEncapsulated() == compress)
        return {};
    gdcm::ImageChangeTransferSyntax change;
    change.SetTransferSyntax(syntax);
    change.SetInput(reader.GetImage());
    if (!change.Change())
        return {};
    const QString target = QDir(directory).filePath(QFileInfo(filePath).fileName());
    gdcm::ImageWriter writer;
    writer.SetFileName(target.toUtf8().constData());
    writer.SetFile(reader.GetFile());
    writer.SetImage(change.GetOutput());
    return writer.Write() ? target : QString();
}

inline QString uncompressedCopy(const QString &filePath, const QString &directory)
{
    return copy(filePath, directory, gdcm::TransferSyntax::ExplicitVRLittleEndian);
}

inline QString compressedCopy(const QString &filePath, const QString &directory)
{
    return copy(filePath, directory, gdcm::TransferSyntax::JPEGLosslessProcess14_1);
}
}
