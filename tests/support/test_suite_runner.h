#pragma once

#include <QLatin1StringView>
#include <QMetaMethod>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QTest>

#include <cstdio>
#include <initializer_list>
#include <vector>

namespace spantui::test {

struct SuiteEntry {
    const char *name;
    QObject *suite;
};

namespace detail {

inline bool takesOptionValue(const QString &arg)
{
    static constexpr QLatin1StringView kValueOpts[] = {
        QLatin1StringView("-o"),
        QLatin1StringView("-maxwarnings"),
        QLatin1StringView("-eventdelay"),
        QLatin1StringView("-keydelay"),
        QLatin1StringView("-mousedelay"),
        QLatin1StringView("-minimumvalue"),
        QLatin1StringView("-minimumtotal"),
        QLatin1StringView("-iterations"),
        QLatin1StringView("-median"),
        QLatin1StringView("-perfcounter"),
    };
    for (const auto opt : kValueOpts) {
        if (arg == opt) return true;
    }
    return false;
}

inline bool hasTestSlot(const QObject *suite, const QString &slotName)
{
    if (!suite || slotName.isEmpty() || slotName == QLatin1StringView("initTestCase")
        || slotName == QLatin1StringView("cleanupTestCase") || slotName == QLatin1StringView("init")
        || slotName == QLatin1StringView("cleanup") || slotName.endsWith(QLatin1StringView("_data"))) {
        return false;
    }
    const QMetaObject *meta = suite->metaObject();
    for (int i = QObject::staticMetaObject.methodCount(); i < meta->methodCount(); ++i) {
        const QMetaMethod m = meta->method(i);
        if (m.access() == QMetaMethod::Private && m.methodType() == QMetaMethod::Slot && m.parameterCount() == 0
            && QString::fromLatin1(m.name()) == slotName) {
            return true;
        }
    }
    return false;
}

} // namespace detail

inline int runSuites(int argc, char **argv, std::initializer_list<SuiteEntry> suites)
{
    QStringList flags{argc > 0 ? QString::fromLocal8Bit(argv[0]) : QString()};
    QStringList selectors;
    for (int i = 1; i < argc; ++i) {
        const QString arg = QString::fromLocal8Bit(argv[i]);
        if (arg.startsWith(QLatin1Char('-'))) {
            flags.append(arg);
            if (detail::takesOptionValue(arg) && i + 1 < argc) flags.append(QString::fromLocal8Bit(argv[++i]));
        } else {
            selectors.append(arg);
        }
    }
    if (selectors.isEmpty()) {
        int status = 0;
        for (const SuiteEntry &entry : suites) {
            if (!entry.suite) continue;
            if (const int rc = QTest::qExec(entry.suite, argc, argv); rc != 0 && status == 0) status = rc;
        }
        return status;
    }

    std::vector<QStringList> perSuite(suites.size());
    for (const QString &selector : selectors) {
        const qsizetype scope = selector.indexOf(QStringLiteral("::"));
        const QString suiteFilter = scope >= 0 ? selector.left(scope) : QString();
        const QString rest = scope >= 0 ? selector.mid(scope + 2) : selector;
        const qsizetype colon = rest.indexOf(QLatin1Char(':'));
        const QString slotName = colon >= 0 ? rest.left(colon) : rest;

        bool matched = false;
        size_t idx = 0;
        for (const SuiteEntry &entry : suites) {
            const bool nameOk = suiteFilter.isEmpty() || (entry.name && suiteFilter == QLatin1StringView(entry.name))
                || (entry.suite && suiteFilter == QLatin1StringView(entry.suite->metaObject()->className()));
            if (nameOk && detail::hasTestSlot(entry.suite, slotName)) {
                perSuite[idx].append(rest);
                matched = true;
            }
            ++idx;
        }
        if (!matched) {
            std::fprintf(stderr, "Unknown test function: %s\n", qPrintable(selector));
            return 1;
        }
    }

    int status = 0;
    size_t idx = 0;
    for (const SuiteEntry &entry : suites) {
        if (!perSuite[idx].isEmpty()) {
            QStringList args = flags;
            args.append(perSuite[idx]);
            if (const int rc = QTest::qExec(entry.suite, args); rc != 0 && status == 0) status = rc;
        }
        ++idx;
    }
    return status;
}

} // namespace spantui::test
