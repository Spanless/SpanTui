#pragma once

#include <QAbstractListModel>
#include <QPointer>
#include <QString>
#include <QStringList>
#include <QVector>

#include <optional>

class QProcess;
class QTcpSocket;

namespace span::remote {

struct TailscalePeer {
    QString id;
    QString machineName;
    QString hostName;
    QString dnsName;
    QString os;
    QStringList addresses;
    bool online = false;
    bool tailscaleSsh = false;
};

struct TailscaleStatus {
    QString backendState;
    QString tailnet;
    QString selfName;
    QVector<TailscalePeer> peers;
};

std::optional<TailscaleStatus> parseTailscaleStatus(const QByteArray &json);

class TailscaleDeviceModel final : public QAbstractListModel {
    Q_OBJECT
    Q_PROPERTY(QString state READ state NOTIFY statusChanged FINAL)
    Q_PROPERTY(QString tailnet READ tailnet NOTIFY statusChanged FINAL)
    Q_PROPERTY(QString selfName READ selfName NOTIFY statusChanged FINAL)
    Q_PROPERTY(QString error READ error NOTIFY statusChanged FINAL)
    Q_PROPERTY(bool refreshing READ refreshing NOTIFY refreshingChanged FINAL)
    Q_PROPERTY(int deviceCount READ deviceCount NOTIFY devicesChanged FINAL)
    Q_PROPERTY(int probingCount READ probingCount NOTIFY devicesChanged FINAL)
    Q_PROPERTY(bool sshOnly READ sshOnly WRITE setSshOnly NOTIFY sshOnlyChanged FINAL)

public:
    enum Role {
        DeviceIdRole = Qt::UserRole + 1,
        NameRole,
        HostNameRole,
        DnsNameRole,
        AddressRole,
        OsRole,
        OnlineRole,
        SshStateRole,
    };

    explicit TailscaleDeviceModel(QObject *parent = nullptr);
    ~TailscaleDeviceModel() override;

    int rowCount(const QModelIndex &parent = {}) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    QString state() const { return m_state; }
    QString tailnet() const { return m_status.tailnet; }
    QString selfName() const { return m_status.selfName; }
    QString error() const { return m_error; }
    bool refreshing() const { return m_query != nullptr || probingCount() > 0; }
    int deviceCount() const { return int(m_devices.size()); }
    int probingCount() const;
    bool sshOnly() const { return m_sshOnly; }
    void setSshOnly(bool sshOnly);

    void setProbePort(quint16 port) { m_probePort = port; }

    static int maxConcurrentProbes();

    Q_INVOKABLE void refresh();

signals:
    void statusChanged();
    void refreshingChanged();
    void devicesChanged();
    void sshOnlyChanged();

private:
    enum class Ssh { Tailscale, Open, Closed, Probing, Offline };
    struct Device {
        TailscalePeer peer;
        Ssh ssh = Ssh::Offline;
    };

    void finishQuery(QProcess *query, bool ran);
    void setState(const QString &state, const QString &error = {});
    void pumpProbes();
    void probe(int deviceIndex);
    void finishProbe(quint64 generation, int deviceIndex, bool open);
    void cancelProbes();
    bool shown(const Device &device) const;
    void rebuildRows();

    QString m_state = QStringLiteral("idle");
    QString m_error;
    TailscaleStatus m_status;
    QVector<Device> m_devices;
    QVector<int> m_rows;
    QPointer<QProcess> m_query;
    QVector<int> m_probeQueue;
    QVector<QPointer<QTcpSocket>> m_probes;
    int m_activeProbes = 0;
    bool m_pumpingProbes = false;
    quint64 m_generation = 0;
    quint16 m_probePort = 22;
    bool m_sshOnly = true;
};

} // namespace span::remote
