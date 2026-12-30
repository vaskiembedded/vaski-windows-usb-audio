# Vaski Windows USB Audio

A low-latency USB Audio Class 2 (UAC2) driver for Windows, with an ASIO driver for music applications. It supports Windows 10 version 2004 and later, and the Rodec MX Modular and Rodec One.

It is based on the [Microsoft Low-Latency Audio driver](https://github.com/microsoft/low-latency-audio).

## Installing

Run the setup program for the processor of the PC: `VaskiUSBAudioSetup-x64.exe` or `VaskiUSBAudioSetup-ARM64.exe`. It installs the driver, the ASIO driver ("Vaski USB ASIO" in music applications) and the settings program. Running a newer one updates them. Uninstall it from the list of installed apps in Windows.

With `/quiet`, it shows nothing and returns 0, 3010 (restart needed) or 1 (failed). `/uninstall` uninstalls.

A setup program with `-test` in its name has a driver that Microsoft did not sign. It is only for test PCs: turn off Secure Boot, run `bcdedit /set testsigning on` as administrator and restart before you use it.

## Building

The ASIO driver needs the Steinberg ASIO SDK, which is not included here. See [src/uac2-asio/asio/README.md](src/uac2-asio/asio/README.md).

`build\build.ps1` builds everything and puts the setup programs in `build\release`. It needs Visual Studio with the Windows Driver Kit. The top of the script explains how to make a setup program with a driver that Microsoft signed.

## License

[GNU General Public License, version 3](LICENSE). See [NOTICE.md](NOTICE.md) for the copyright holders and the licenses of the original driver and the ASIO SDK.

## Acknowledgements

The original UAC2 driver and its ASIO components were developed by Microsoft in partnership with Yamaha Corporation of Japan, and Qualcomm. Thank you to these companies for their continued support for musicians and low-latency audio on Windows.

## Contributing

Contributions are welcome. By contributing, you agree to license your contribution under the same license.
