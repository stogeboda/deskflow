/*
 * Deskflow -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2026 Deskflow Developers
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#pragma once

#include "arch/Arch.h"
#include "base/Log.h"

#include <QTemporaryDir>
#include <QTest>

#include <memory>

class AppUtil;
class EventQueue;

namespace deskflow {

class EiComputer;
class EisServer;

//! Runs EiComputer as a client against an in-process libeis server
class EiComputerEmulationTests : public QObject
{
  Q_OBJECT

public:
  EiComputerEmulationTests();
  ~EiComputerEmulationTests() override;

private Q_SLOTS:
  void initTestCase();
  void init();
  void cleanup();
  void devicesResumed_cursorAlreadyOnComputer_allInputDelivered();
  void devicesResumed_cursorNotOnComputer_noneEmulating();
  void sessionRecreated_cursorOnComputer_allInputDelivered();
  void sessionClosed_whileEmulating_emulationStateReset();
  void deviceReplaced_whileEmulating_allInputDelivered();

private:
  void dispatch();
  void addDevices();
  void sendInput();

  Arch m_arch;
  Log m_log;
  QTemporaryDir m_dir;
  std::unique_ptr<AppUtil> m_appUtil;
  std::unique_ptr<EisServer> m_server;
  std::unique_ptr<EventQueue> m_events;
  std::unique_ptr<EiComputer> m_computer;
};

} // namespace deskflow
