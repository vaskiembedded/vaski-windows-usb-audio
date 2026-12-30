# Steinberg ASIO SDK

The ASIO SDK files go in this folder. Download the SDK from [Steinberg](https://www.steinberg.net/developers/). Use ASIO SDK 2.3.5 or later. The build stops with an error if the files here come from an older SDK.

Copy these files from the SDK's `common` folder, without changing them:

```
asio.h
asiosys.h
combase.cpp
combase.h
iasiodrv.h
register.cpp
wxdebug.h
```

## Rights

Steinberg offers the ASIO SDK under the Steinberg ASIO License or the GNU General Public License version 3. This project uses it under GPL version 3. See [NOTICE.md](../../../NOTICE.md).

The SDK files are not part of this repo, and git ignores them here.

## Trademark

ASIO is a trademark and software of Steinberg Media Technologies GmbH
