/*
 * Deskflow -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2026 Deskflow Developers
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#include "EiComputerEmulationTests.h"

#include "base/EventQueue.h"
#include "common/Settings.h"
#include "deskflow/AppUtil.h"
#include "platform/EiComputer.h"

#include <libeis.h>

#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace {

// EiKeyState needs an app util instance
class TestAppUtil : public AppUtil
{
public:
  int run() override
  {
    return 0;
  }

  std::vector<std::string> getKeyboardLayoutList() override
  {
    return {"en"};
  }

  std::string getCurrentLanguageCode() override
  {
    return "en";
  }
};

constexpr auto Pointer = "pointer";
constexpr auto Keyboard = "keyboard";
constexpr auto Absolute = "absolute";
const std::set<std::string> AllDevices = {Pointer, Keyboard, Absolute};

constexpr std::uint32_t KeyA = 30; // KEY_A in linux/input-event-codes.h

} // namespace

namespace deskflow {

//! Minimal EIS implementation that adds and resumes its devices one at a time, like mutter does
class EisServer
{
public:
  explicit EisServer(const QByteArray &socketPath) : m_eis{eis_new(nullptr)}
  {
    m_isListening = eis_setup_backend_socket(m_eis, socketPath.constData()) == 0;
  }

  ~EisServer()
  {
    for (const auto &[name, device] : m_devices)
      eis_device_unref(device);
    if (m_seat)
      eis_seat_unref(m_seat);
    eis_unref(m_eis);
  }

  EisServer(const EisServer &) = delete;
  EisServer &operator=(const EisServer &) = delete;

  bool isListening() const
  {
    return m_isListening;
  }

  //! True once the client bound the seat of its current session
  bool isBound() const
  {
    return m_isBound;
  }

  void addDevice(const std::string &name)
  {
    auto device = eis_seat_new_device(m_seat);
    eis_device_configure_name(device, name.c_str());
    if (name == Keyboard) {
      eis_device_configure_capability(device, EIS_DEVICE_CAP_KEYBOARD);
    } else {
      eis_device_configure_capability(
          device, name == Pointer ? EIS_DEVICE_CAP_POINTER : EIS_DEVICE_CAP_POINTER_ABSOLUTE
      );
      eis_device_configure_capability(device, EIS_DEVICE_CAP_BUTTON);
      eis_device_configure_capability(device, EIS_DEVICE_CAP_SCROLL);
    }
    if (name == Absolute) {
      auto region = eis_device_new_region(device);
      eis_region_set_size(region, 1920, 1080);
      eis_region_add(region);
      eis_region_unref(region);
    }
    eis_device_add(device);
    eis_device_resume(device);
    m_devices[name] = device;
  }

  void removeDevice(const std::string &name)
  {
    eis_device_remove(m_devices.at(name));
    eis_device_unref(m_devices.at(name));
    m_devices.erase(name);
    m_emulating.erase(name);
  }

  void dispatch()
  {
    eis_dispatch(m_eis);
    while (auto event = eis_get_event(m_eis)) {
      handleEvent(event);
      eis_event_unref(event);
    }
  }

  //! Names of the devices the client is currently emulating
  const std::set<std::string> &emulating() const
  {
    return m_emulating;
  }

  //! Names of the devices that delivered input since the last call
  std::set<std::string> takeInput()
  {
    return std::exchange(m_input, {});
  }

private:
  void handleEvent(eis_event *event)
  {
    auto device = eis_event_get_device(event);
    switch (eis_event_get_type(event)) {
    case EIS_EVENT_CLIENT_CONNECT:
      startSession(eis_event_get_client(event));
      break;
    case EIS_EVENT_SEAT_BIND:
      m_isBound = m_isBound || eis_event_get_seat(event) == m_seat;
      break;
    case EIS_EVENT_DEVICE_START_EMULATING:
      m_emulating.insert(eis_device_get_name(device));
      break;
    case EIS_EVENT_DEVICE_STOP_EMULATING:
      m_emulating.erase(eis_device_get_name(device));
      break;
    case EIS_EVENT_POINTER_MOTION:
    case EIS_EVENT_POINTER_MOTION_ABSOLUTE:
    case EIS_EVENT_KEYBOARD_KEY:
      m_input.insert(eis_device_get_name(device));
      break;
    default:
      break;
    }
  }

  void startSession(eis_client *client)
  {
    for (const auto &[name, device] : m_devices)
      eis_device_unref(device);
    m_devices.clear();
    m_emulating.clear();
    m_input.clear();
    m_isBound = false;
    if (m_seat)
      eis_seat_unref(m_seat);

    eis_client_connect(client);
    m_seat = eis_client_new_seat(client, "seat");
    for (auto capability :
         {EIS_DEVICE_CAP_POINTER, EIS_DEVICE_CAP_POINTER_ABSOLUTE, EIS_DEVICE_CAP_KEYBOARD, EIS_DEVICE_CAP_BUTTON,
          EIS_DEVICE_CAP_SCROLL})
      eis_seat_configure_capability(m_seat, capability);
    eis_seat_add(m_seat);
  }

  eis *m_eis = nullptr;
  eis_seat *m_seat = nullptr;
  std::map<std::string, eis_device *> m_devices;
  std::set<std::string> m_emulating;
  std::set<std::string> m_input;
  bool m_isListening = false;
  bool m_isBound = false;
};

EiComputerEmulationTests::EiComputerEmulationTests() = default;
EiComputerEmulationTests::~EiComputerEmulationTests() = default;

void EiComputerEmulationTests::initTestCase()
{
  m_arch.init();
  m_log.setFilter(LogLevel::Level::Debug);
  m_appUtil = std::make_unique<TestAppUtil>();
  QVERIFY(m_dir.isValid());
  Settings::setSettingsFile(m_dir.filePath("settings.conf"));
}

void EiComputerEmulationTests::init()
{
  const auto socketPath = m_dir.filePath("eis").toLocal8Bit();
  qputenv("LIBEI_SOCKET", socketPath);
  m_server = std::make_unique<EisServer>(socketPath);
  QVERIFY(m_server->isListening());

  m_events = std::make_unique<EventQueue>();
  m_computer = std::make_unique<EiComputer>(false, m_events.get(), false);
  dispatch();
  QVERIFY(m_server->isBound());
}

void EiComputerEmulationTests::cleanup()
{
  m_computer.reset();
  m_events.reset();
  m_server.reset();
}

void EiComputerEmulationTests::dispatch()
{
  // Both sides share this thread, so alternate until each has handled what the other one sent.
  for (int i = 0; i < 5; ++i) {
    m_server->dispatch();
    m_computer->handleSystemEvent(Event());
  }
}

void EiComputerEmulationTests::addDevices()
{
  for (const auto &name : {Pointer, Keyboard, Absolute}) {
    m_server->addDevice(name);
    dispatch();
  }
}

void EiComputerEmulationTests::sendInput()
{
  m_computer->fakeMouseMove(100, 100);
  m_computer->fakeMouseRelativeMove(1, 1);
  m_computer->fakeKey(KeyA, true);
  m_computer->fakeKey(KeyA, false);
  dispatch();
}

void EiComputerEmulationTests::devicesResumed_cursorAlreadyOnComputer_allInputDelivered()
{
  m_computer->enter();
  addDevices();
  QCOMPARE(m_server->emulating(), AllDevices);

  sendInput();
  QCOMPARE(m_server->takeInput(), AllDevices);
}

void EiComputerEmulationTests::devicesResumed_cursorNotOnComputer_noneEmulating()
{
  addDevices();
  QVERIFY(m_server->emulating().empty());

  m_computer->enter();
  sendInput();
  QCOMPARE(m_server->takeInput(), AllDevices);

  m_computer->leave();
  dispatch();
  QVERIFY(m_server->emulating().empty());
}

void EiComputerEmulationTests::sessionRecreated_cursorOnComputer_allInputDelivered()
{
  addDevices();
  m_computer->enter();
  sendInput();
  QCOMPARE(m_server->takeInput(), AllDevices);

  // The portal can close the session without a disconnect from the EIS side.
  m_computer->handlePortalSessionClosed();
  QCOMPARE(ei_setup_backend_socket(m_computer->m_ei, nullptr), 0);
  dispatch();
  QVERIFY(m_server->isBound());
  addDevices();

  sendInput();
  QCOMPARE(m_server->takeInput(), AllDevices);
}

void EiComputerEmulationTests::sessionClosed_whileEmulating_emulationStateReset()
{
  addDevices();
  m_computer->enter();
  sendInput();
  QVERIFY(m_computer->m_isEmulating);
  QVERIFY(m_computer->m_idleEmulationTimer);

  m_computer->handlePortalSessionClosed();

  // A timer left over from the old session would stop emulation in the next one.
  QVERIFY(!m_computer->m_isEmulating);
  QVERIFY(!m_computer->m_idleEmulationTimer);
}

void EiComputerEmulationTests::deviceReplaced_whileEmulating_allInputDelivered()
{
  addDevices();
  m_computer->enter();
  sendInput();
  QCOMPARE(m_server->takeInput(), AllDevices);

  // mutter replaces the keyboard when the keymap changes
  m_server->removeDevice(Keyboard);
  dispatch();
  m_server->addDevice(Keyboard);
  dispatch();

  sendInput();
  QCOMPARE(m_server->takeInput(), AllDevices);
}

} // namespace deskflow

QTEST_MAIN(deskflow::EiComputerEmulationTests)
