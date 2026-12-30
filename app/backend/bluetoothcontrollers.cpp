#include "bluetoothcontrollers.h"
#include "utils.h"

#include <QProcess>
#include <QTimer>
#include <QVariantMap>

#include <algorithm>
#include <memory>

namespace {
    // Reading the device list and its state is local work. Connecting can make
    // BlueZ wait for the device to answer, which takes a while for a pad that
    // is switched off, so that attempt gets a much longer leash.
    constexpr int kListTimeoutMs = 10 * 1000;
    constexpr int kInfoTimeoutMs = 10 * 1000;
    constexpr int kConnectTimeoutMs = 30 * 1000;

    bool looksLikeMac(const QString& value)
    {
        if (value.length() != 17) {
            return false;
        }

        for (int i = 0; i < value.length(); i++) {
            const QChar c = value[i];
            if (i % 3 == 2) {
                if (c != ':') {
                    return false;
                }
            }
            else if (!c.isDigit() && !(c >= 'a' && c <= 'f') && !(c >= 'A' && c <= 'F')) {
                return false;
            }
        }

        return true;
    }

    bool isGamepadIcon(const QString& icon)
    {
        return icon == "input-gaming" || icon == "input-gamepad" || icon == "input-joystick";
    }
}

BluetoothControllers::BluetoothControllers(QObject* parent)
    : QObject(parent)
{
    m_tool = Utils::findProgram("bluetoothctl");
}

QVariantList BluetoothControllers::devices() const
{
    QVariantList list;
    for (const Device& device : m_devices) {
        QVariantMap entry;
        entry.insert("mac", device.mac);
        entry.insert("name", device.name);
        entry.insert("connected", device.connected);
        entry.insert("paired", device.paired);
        entry.insert("gamepad", device.gamepad);
        list.append(entry);
    }
    return list;
}

void BluetoothControllers::runTool(const QStringList& args, int timeoutMs,
                                   const std::function<void(int, bool, const QString&)>& handler)
{
    if (m_tool.isEmpty()) {
        handler(-1, false, tr("bluetoothctl could not be found on this system."));
        return;
    }

    auto* process = new QProcess(this);
    process->setProcessChannelMode(QProcess::MergedChannels);

    // Hands the result over exactly once, whether the command finished,
    // failed to start or had to be killed by the timeout.
    auto replied = std::make_shared<bool>(false);
    auto reply = [process, replied, handler](bool timedOut) {
        if (*replied) {
            return;
        }
        *replied = true;

        const QString output = QString::fromLocal8Bit(process->readAll()).trimmed();
        const bool ok = !timedOut &&
                process->exitStatus() == QProcess::NormalExit &&
                process->exitCode() == 0;

        QString detail = output;
        if (timedOut) {
            detail = output.isEmpty() ?
                        tr("the command did not finish in time") :
                        output + "\n" + tr("the command did not finish in time");
        }

        handler(timedOut ? -1 : process->exitCode(), ok, detail);
        process->deleteLater();
    };

    connect(process, &QProcess::finished, this,
            [reply](int, QProcess::ExitStatus) {
                reply(false);
            });
    connect(process, &QProcess::errorOccurred, this,
            [reply](QProcess::ProcessError error) {
                if (error == QProcess::FailedToStart) {
                    reply(false);
                }
            });

    // The timer belongs to the process, so it disappears with it. It is
    // started before the process to keep the ordering simple if starting
    // the command reports an error right away.
    auto* timeout = new QTimer(process);
    timeout->setSingleShot(true);
    connect(timeout, &QTimer::timeout, this, [this, process, reply]() {
        if (process->state() != QProcess::Running) {
            return; // The command already reported its result
        }

        // Drop our handlers first so the kill cannot produce a second reply
        process->disconnect(this);
        process->kill();
        process->waitForFinished(1000);
        reply(true);
    });
    timeout->start(timeoutMs);

    process->start(m_tool, args);
}

void BluetoothControllers::refresh()
{
    if (m_tool.isEmpty()) {
        // The tool can be installed after the app was started
        m_tool = Utils::findProgram("bluetoothctl");
        if (!m_tool.isEmpty()) {
            emit availableChanged();
        }
        else {
            setStatusText(tr("bluetoothctl could not be found on this system."));
            if (!m_pendingConnectName.isEmpty()) {
                const QString wanted = m_pendingConnectName;
                m_pendingConnectName.clear();
                emit operationFailed(wanted, m_statusText);
            }
            return;
        }
    }

    if (m_busy) {
        return; // An operation is already running
    }

    setBusy(true);
    setStatusText(QString());
    m_staging.clear();
    m_pendingQueries = 0;

    // The plain device list is exactly what "bluetoothctl devices" prints
    // on the command line: every device BlueZ knows about, paired or not.
    // Restricting the list to paired devices hides controllers that show up
    // here but are (or report themselves as) unpaired, so the per-device
    // query below only adds the connection state to the full list.
    runTool({ "devices" }, kListTimeoutMs,
            [this](int, bool ok, const QString& output) {
                parseDeviceList(output, &m_staging);
                if (m_staging.isEmpty()) {
                    setStatusText(ok ?
                                      tr("No Bluetooth devices were found.") :
                                      (output.isEmpty() ?
                                           tr("The Bluetooth device list could not be read.") :
                                           output));
                    if (!ok && !m_devices.isEmpty()) {
                        // A failed read (timeout, bluetoothctl hiccup) must
                        // not blank a list that was fine a moment ago, so
                        // the devices of the last successful read are kept.
                        m_staging = m_devices;
                    }
                    finishRefresh();
                    return;
                }
                queryDeviceStates();
            });
}

void BluetoothControllers::queryDeviceStates()
{
    if (m_staging.isEmpty()) {
        finishRefresh();
        return;
    }

    // One "info" call per device, all running at once. The list itself does
    // not change while they are in flight because refresh() refuses to start
    // while a busy operation is running.
    m_pendingQueries = m_staging.size();
    for (int i = 0; i < m_staging.size(); i++) {
        runTool({ "info", m_staging[i].mac }, kInfoTimeoutMs,
                [this, i](int, bool ok, const QString& output) {
                    if (ok) {
                        parseDeviceInfo(output, &m_staging[i]);
                    }

                    m_pendingQueries--;
                    if (m_pendingQueries <= 0) {
                        finishRefresh();
                    }
                });
    }
}

void BluetoothControllers::finishRefresh()
{
    // Everything BlueZ knows about is listed, paired or not: a device that
    // shows up in "bluetoothctl devices" must show up here too, otherwise
    // the UI cannot connect to it.
    QList<Device> result = m_staging;

    // Controllers first, then alphabetically, so the pad the user is after
    // is at the top of the dialog and not buried between a mouse and a
    // headset.
    std::sort(result.begin(), result.end(), [](const Device& a, const Device& b) {
        if (a.gamepad != b.gamepad) {
            return a.gamepad;
        }
        return QString::localeAwareCompare(a.name, b.name) < 0;
    });

    m_staging.clear();
    m_pendingQueries = 0;
    m_devices = result;

    if (m_devices.isEmpty() && m_statusText.isEmpty()) {
        setStatusText(tr("No Bluetooth devices were found."));
    }

    setBusy(false);
    emit devicesChanged();

    // A connect was requested through connectByName() while this list was
    // being read. Now that the devices are known, the name (or MAC) can be
    // resolved to the actual device.
    if (!m_pendingConnectName.isEmpty()) {
        const QString wanted = m_pendingConnectName;
        m_pendingConnectName.clear();

        QString mac;
        for (const Device& device : m_devices) {
            if (device.mac.compare(wanted, Qt::CaseInsensitive) == 0 ||
                    device.name.compare(wanted, Qt::CaseInsensitive) == 0) {
                mac = device.mac;
                break;
            }
        }

        if (mac.isEmpty()) {
            const QString detail = tr("No Bluetooth device named \"%1\" was found.").arg(wanted);
            setStatusText(detail);
            emit operationFailed(wanted, detail);
        }
        else {
            runOperation(mac, true);
        }
    }
}

void BluetoothControllers::connectDevice(const QString& mac)
{
    runOperation(mac, true);
}

void BluetoothControllers::disconnectDevice(const QString& mac)
{
    runOperation(mac, false);
}

void BluetoothControllers::connectByName(const QString& target)
{
    const QString wanted = target.trimmed();
    if (wanted.isEmpty()) {
        return;
    }

    // A connect or disconnect is already running. Nothing can be queued
    // behind it, so the request is dropped rather than silently merged
    // with the operation in flight.
    if (!m_pendingMac.isEmpty()) {
        return;
    }

    if (looksLikeMac(wanted)) {
        if (!m_busy) {
            connectDevice(wanted);
            return;
        }

        // A list read is running. Resolving a MAC does not need it, but
        // the operation can only start once the read has finished, so it
        // is handed to finishRefresh() like a name would be.
        m_pendingConnectName = wanted;
        return;
    }

    // Not a MAC: the device list has to be read first to turn the name
    // into an address. If a read is already in flight, finishRefresh()
    // will pick the name up; otherwise one is started here.
    m_pendingConnectName = wanted;
    if (!m_busy) {
        refresh();
    }
}

void BluetoothControllers::runOperation(const QString& mac, bool connect)
{
    if (mac.isEmpty() || m_busy) {
        return;
    }

    if (m_tool.isEmpty()) {
        const QString detail = tr("bluetoothctl could not be found on this system.");
        setStatusText(detail);
        emit operationFailed(mac, detail);
        return;
    }

    setBusy(true);
    setPendingMac(mac);

    // Handles the result of the actual connect or disconnect command.
    auto finished = [this, mac](int exitCode, bool ok, const QString& output) {
        // Some bluetoothctl builds print a refused connection but
        // still exit with 0, so the text is inspected as well.
        const bool success = ok &&
                !output.contains("Failed", Qt::CaseInsensitive) &&
                !output.contains("Error", Qt::CaseInsensitive);

        setPendingMac(QString());

        if (success) {
            // Read the state back so the list shows what BlueZ did
            setBusy(false);
            refresh();
            return;
        }

        QString detail = output;
        if (detail.isEmpty()) {
            detail = exitCode >= 0 ?
                        tr("bluetoothctl exited with code %1").arg(exitCode) :
                        tr("the command did not finish in time");
        }

        setBusy(false);
        setStatusText(detail);
        emit operationFailed(mac, detail);
    };

    if (connect) {
        // Some controllers only build a working link when the old one is
        // dropped first, so every connect is preceded by a disconnect.
        // The result of that disconnect is ignored: the device may simply
        // not be connected right now, which is not an error.
        setStatusText(tr("Resetting the connection to %1…").arg(mac));
        runTool({ "disconnect", mac }, kConnectTimeoutMs,
                [this, mac, finished](int, bool, const QString&) {
                    setStatusText(tr("Connecting to %1…").arg(mac));
                    runTool({ "connect", mac }, kConnectTimeoutMs, finished);
                });
        return;
    }

    setStatusText(tr("Disconnecting %1…").arg(mac));
    runTool({ "disconnect", mac }, kConnectTimeoutMs, finished);
}

void BluetoothControllers::setBusy(bool busy)
{
    if (m_busy == busy) {
        return;
    }
    m_busy = busy;
    emit busyChanged();
}

void BluetoothControllers::setStatusText(const QString& text)
{
    if (m_statusText == text) {
        return;
    }
    m_statusText = text;
    emit statusTextChanged();
}

void BluetoothControllers::setPendingMac(const QString& mac)
{
    if (m_pendingMac == mac) {
        return;
    }
    m_pendingMac = mac;
    emit pendingMacChanged();
}

void BluetoothControllers::parseDeviceList(const QString& output, QList<Device>* devices)
{
    const QStringList lines = output.split('\n');
    for (const QString& line : lines) {
        const QString text = line.trimmed();
        if (!text.startsWith("Device ")) {
            continue;
        }

        // "Device AA:BB:CC:DD:EE:FF Some Device Name"
        const QString rest = text.mid(7);
        const int separator = rest.indexOf(' ');
        const QString mac = separator >= 0 ? rest.left(separator) : rest;
        if (!looksLikeMac(mac)) {
            continue;
        }

        const QString name = separator >= 0 ? rest.mid(separator + 1).trimmed() : QString();

        Device device;
        device.mac = mac;
        device.name = name.isEmpty() ? mac : name;
        devices->append(device);
    }
}

void BluetoothControllers::parseDeviceInfo(const QString& output, Device* device)
{
    QString alias;
    QString name;
    QString icon;

    const QStringList lines = output.split('\n');
    for (const QString& line : lines) {
        const QString text = line.trimmed();
        if (text.startsWith("Connected:")) {
            device->connected = text.contains("yes", Qt::CaseInsensitive);
        }
        else if (text.startsWith("Paired:")) {
            device->paired = text.contains("yes", Qt::CaseInsensitive);
        }
        else if (text.startsWith("Alias:")) {
            alias = text.mid(6).trimmed();
        }
        else if (text.startsWith("Name:")) {
            name = text.mid(5).trimmed();
        }
        else if (text.startsWith("Icon:")) {
            icon = text.mid(5).trimmed();
        }
        else if (text.startsWith("Appearance:") && text.contains("0x03c4")) {
            // The class of device for a gaming controller, used when the
            // BlueZ version does not report an icon for it
            device->gamepad = true;
        }
    }

    if (!alias.isEmpty()) {
        device->name = alias;
    }
    else if (!name.isEmpty()) {
        device->name = name;
    }

    device->icon = icon;
    device->gamepad = device->gamepad || isGamepadIcon(icon);
}
