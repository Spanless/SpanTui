#pragma once

#include <QString>

class QSqlDatabase;

namespace span::core {

bool migrateWorkspaceDatabase(QSqlDatabase &database, QString *errorMessage = nullptr);

}
