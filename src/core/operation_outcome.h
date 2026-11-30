#pragma once

#include <QMetaType>

namespace span::core {

enum class OperationOutcome {
    Succeeded = 0,
    Failed,
    Cancelled,
};

}

Q_DECLARE_METATYPE(span::core::OperationOutcome)
