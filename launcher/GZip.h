#pragma once
#include <QByteArray>
#include <QFile>

namespace GZip {

bool unzip(const QByteArray& compressedBytes, QByteArray& uncompressedBytes, qsizetype maxOutputBytes = 64 * 1024 * 1024);
bool zip(const QByteArray& uncompressedBytes, QByteArray& compressedBytes);
QString readGzFileByBlocks(QFile* source, std::function<bool(const QByteArray&)> handleBlock);

}  // namespace GZip
