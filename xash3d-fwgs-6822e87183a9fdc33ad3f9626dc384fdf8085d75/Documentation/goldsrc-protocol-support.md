# Support for GoldSrc network protocol

Xash3D FWGS supports connecting to GoldSrc servers running Steam protocol 48 and WON protocols 46 and 45.

For connecting to GoldSrc-based servers, use one of these commands:
```
connect ip:port          // auto-detects Steam 48 or WON 46/45
connect ip:port gs       // Steam GoldSrc protocol 48 (also accepts 48 or goldsrc)
connect ip:port won      // WON GoldSrc protocol 46 (also accepts 46)
connect ip:port won45    // WON GoldSrc protocol 45 (also accepts 45)
```

When connecting without an explicit protocol argument, the engine detects Steam or WON from the server's challenge response and retries with protocol 48, 46, or 45 if the server rejects with a different protocol version.

## Steam servers (protocol 48)

You need to use [Steam API broker](https://github.com/FWGS/steam-broker) and have purchased Half-Life 1 on your Steam account to be able to join Steam GoldSrc servers.

Broker will run on your PC and will be responsible for communicating with Steam client and obtaining auth tickets.
Also, make sure to set that broker as current ticket generator using console or edit `config.cfg` file manually:
```
cl_ticket_generator steam
```

If you want to join GoldSrc servers from other device (Android/iOS or console), make sure to set proper broker IP address with `cl_steam_broker_addr` console variable. Default value assumed that broker is running on the same device as game client.

## WON servers (protocols 46 and 45)

WON servers (pre-Steam Half-Life 1.1.x.x) use CD-key hash authentication (`prot 2`) instead of Steam tickets, so Steam API broker is not required.

## Known issues

By the way, we encountered that some GoldSrc-based servers are recognizing Xash3D clients as "fake clients" and banning/kicking them. Maybe this problem will be
solved along with better compatibility with GoldSrc behavior, but may be not - we don't know logic behind this fake client checks.
