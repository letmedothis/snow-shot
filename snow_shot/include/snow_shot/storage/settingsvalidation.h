// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QJsonValue>
#include <QMap>
#include <QString>

namespace snow_shot::storage {

[[nodiscard]] bool settingsLayoutComplete(const QString& key, const QJsonValue& raw);

[[nodiscard]] bool settingsShortcutChangesValid(const QMap<QString, QJsonValue>& current,
                                                const QMap<QString, QJsonValue>& changes);

} // namespace snow_shot::storage
