# Notices

Vaski Windows USB Audio
Copyright (c) 2026 Vaski Embedded BV

This program is free software: you can redistribute it and/or modify it under the terms of version 3 of the GNU General Public License, as published by the Free Software Foundation (SPDX: `GPL-3.0-only`).

This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the GNU General Public License in [LICENSE](LICENSE) for more details.

It is based on, and uses, the work of others, listed below.

## Microsoft Low-Latency Audio driver (original source)

The USB Audio Class 2 driver, the ASIO driver, and the tools and installers around them come from the Microsoft Low-Latency Audio project:

- Source: https://github.com/microsoft/low-latency-audio
- Based on commit `bd3e2315543b6db980e1c13a09ce0910ba2b0470` (25 December 2026)
- Copyright (c) Microsoft Corporation
- Copyright (c) Yamaha Corporation
- License: MIT, in [licenses/low-latency-audio-MIT.txt](licenses/low-latency-audio-MIT.txt)

The original code stays available under the MIT license, and the copyright and license lines in its files are kept. In a file that has been changed here, those lines describe the original code.

### Changes

**This is a modified version.** Vaski Embedded BV has changed it since 29 December 2026. The git history lists the changes and their dates.

These changes are licensed under GPL version 3 only. That includes the ones committed before this notice was added, when the repository still contained only the MIT license.

This project is not made, endorsed or supported by Microsoft or Yamaha.

## Steinberg ASIO SDK

The ASIO driver in `src/uac2-asio` is built with the Steinberg ASIO SDK, version 2.3.5:

- Source: https://www.steinberg.net/developers/
- (c) 2026, Steinberg Media Technologies GmbH, All Rights Reserved
- License: the Steinberg ASIO License or, alternatively, the GNU General Public License version 3

**This project uses the ASIO SDK under the GNU General Public License version 3**, not under the Steinberg ASIO License. Steinberg has offered this choice since version 2.3.4 of the SDK.

The SDK files are used without changes and are not included in this repository. See [src/uac2-asio/asio/README.md](src/uac2-asio/asio/README.md) for the files that the build needs. Three of them (`combase.cpp`, `combase.h` and `wxdebug.h`) carry their own notice: Copyright (c) 1992 - 1996 Microsoft Corporation. All Rights Reserved.

ASIO is a trademark and software of Steinberg Media Technologies GmbH.

## Windows Implementation Library (WIL)

The drivers are built with WIL, which NuGet downloads during the build:

- Source: https://github.com/microsoft/wil
- Copyright (c) Microsoft Corporation. All rights reserved.
- License: MIT
