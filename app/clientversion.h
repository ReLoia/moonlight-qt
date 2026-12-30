#pragma once

#include <QString>

namespace ClientVersion {
inline constexpr char DisplayName[] = "re:moonlight";
inline constexpr char Version[] = "2026.12.2";

inline QString description()
{
    return QStringLiteral("%1 %2 (Moonlight Qt %3)")
        .arg(QString::fromLatin1(DisplayName), QString::fromLatin1(Version), QStringLiteral(VERSION_STR));
}
}
