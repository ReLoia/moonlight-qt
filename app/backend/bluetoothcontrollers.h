#pragma once

#include <QObject>
#include <QStringList>
#include <QVariantList>

#include <functional>

// Lists the Bluetooth devices BlueZ has paired and connects or disconnects
// them on demand. This gives the UI the same capability a user has on the
// command line, which is needed for controllers that are paired but do not
// connect on their own:
//   bluetoothctl devices Paired
//   bluetoothctl info <MAC>
//   bluetoothctl connect <MAC>
class BluetoothControllers : public QObject
{
    Q_OBJECT

public:
    explicit BluetoothControllers(QObject* parent = nullptr);

    // Paired devices. Every entry is a map with the keys mac, name,
    // connected and gamepad.
    Q_PROPERTY(QVariantList devices READ devices NOTIFY devicesChanged)
    // True while the device list is read or a connect/disconnect runs
    Q_PROPERTY(bool busy READ busy NOTIFY busyChanged)
    // MAC of the device an operation runs for ("" when idle)
    Q_PROPERTY(QString pendingMac READ pendingMac NOTIFY pendingMacChanged)
    // Status or error line shown above the device list
    Q_PROPERTY(QString statusText READ statusText NOTIFY statusTextChanged)
    // False when bluetoothctl cannot be found on this system
    Q_PROPERTY(bool available READ available NOTIFY availableChanged)

    Q_INVOKABLE void refresh();
    Q_INVOKABLE void connectDevice(const QString& mac);
    Q_INVOKABLE void disconnectDevice(const QString& mac);

    QVariantList devices() const;
    bool busy() const { return m_busy; }
    QString pendingMac() const { return m_pendingMac; }
    QString statusText() const { return m_statusText; }
    bool available() const { return !m_tool.isEmpty(); }

signals:
    void devicesChanged();
    void busyChanged();
    void pendingMacChanged();
    void statusTextChanged();
    void availableChanged();

    // A connect or disconnect request did not go through. detail carries what
    // bluetoothctl printed, so the exact reason can be shown to the user.
    void operationFailed(const QString& mac, const QString& detail);

private:
    struct Device {
        QString mac;
        QString name;
        QString icon;
        bool connected = false;
        bool paired = true;
        bool gamepad = false;
    };

    // Runs bluetoothctl with the given arguments. handler is called exactly
    // once with the exit code, whether the command succeeded and the combined
    // output. Commands that do not finish within timeoutMs are killed and
    // reported as a failure.
    void runTool(const QStringList& args, int timeoutMs,
                 const std::function<void(int, bool, const QString&)>& handler);

    void queryDeviceStates();
    void finishRefresh();
    void runOperation(const QString& mac, bool connect);

    void setBusy(bool busy);
    void setStatusText(const QString& text);
    void setPendingMac(const QString& mac);

    static void parseDeviceList(const QString& output, QList<Device>* devices);
    static void parseDeviceInfo(const QString& output, Device* device);

    QString m_tool;
    QString m_statusText;
    QString m_pendingMac;
    bool m_busy = false;

    // Devices currently published to QML and the list being assembled while
    // a refresh is in flight.
    QList<Device> m_devices;
    QList<Device> m_staging;
    int m_pendingQueries = 0;
};
