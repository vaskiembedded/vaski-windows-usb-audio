# Vaski Windows USB Audio

A low-latency USB Audio Class 2 (UAC2) driver for Windows, with an ASIO driver for music applications. It supports Windows 10 version 2004 and later, and the Rodec MX Modular mixer.

It is based on the [Microsoft Low-Latency Audio driver](https://github.com/microsoft/low-latency-audio).

## Building

The ASIO driver needs the Steinberg ASIO SDK, which is not included here. See [src/uac2-asio/asio/README.md](src/uac2-asio/asio/README.md).

## License

[GNU General Public License, version 3](LICENSE). See [NOTICE.md](NOTICE.md) for the copyright holders and the licenses of the original driver and the ASIO SDK.

## Acknowledgements

The original UAC2 driver and its ASIO components were developed by Microsoft in partnership with Yamaha Corporation of Japan, and Qualcomm. Thank you to these companies for their continued support for musicians and low-latency audio on Windows.

## Contributing

Contributions are welcome. By contributing, you agree to license your contribution under the same license.
