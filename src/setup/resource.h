// Copyright (c) 2026 Vaski Embedded BV
// SPDX-License-Identifier: GPL-3.0-only
// ============================================================================
// This is part of Vaski Windows USB Audio, which is based on the Microsoft
// Low-Latency Audio driver project. See LICENSE and NOTICE.md.
// ============================================================================

#pragma once

// The files that the setup program installs
#define IDR_DRIVER_INF       101
#define IDR_DRIVER_SYS       102
#define IDR_DRIVER_CAT       103
#define IDR_ASIO_DLL         104
#define IDR_SETTINGS_PROGRAM 105
#define IDR_LICENSE          106

// Only in a setup program with a test-signed driver
#define IDR_TEST_CERTIFICATE 110
