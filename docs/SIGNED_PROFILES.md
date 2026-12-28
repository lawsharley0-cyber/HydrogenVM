# Picture improvement packs

The iPhone app accepts one signed pack at a time. A pack changes the default for
Sharper 2D on the next game launch. A saved choice, including Off, takes priority.

## One-time setup for the owner

Run these commands from the checkout on a computer you control, with Python 3 and OpenSSL 3.
Keep a secure backup of the private file. Never share it or put it in Git, chat or CI.
Use a new directory so an existing signing key cannot be overwritten.

```sh
umask 077
mkdir "$HOME/hvm-signing" && python3 tools/pack_sign.py keygen \
  --private "$HOME/hvm-signing/private.pem" --public "$HOME/hvm-signing/public.pem"
```

Only the printed **PackPublicKey** value is needed by the app.
Add it as a string under that name in the root dictionary of
`app/HydrogenVM/Info.plist` and rebuild. Without a key the app refuses all packs.
The test key in ProfileTests.swift is for tests only.

## Make a pack

Save this as payload.json, replacing the example bundle identifier. Use a positive
integer written as a string and increase it with each release.

```json
{"schema_version":1,"pack_version":"1","sections":{"compat_profiles":{"test.example":{"sharp2D":true}}}}
```

```sh
python3 tools/pack_sign.py sign --in payload.json --private "$HOME/hvm-signing/private.pem" --out picture.hvmp.json
python3 tools/pack_sign.py verify --pack picture.hvmp.json --public "$HOME/hvm-signing/public.pem"
```

The general signing tool can sign more sections than this app supports.
Use only the profile format above, up to 1,000 games and 512 KiB total.
The envelope holds the exact signed bytes as Base64. Re-sign any experimental
packs made before this format was introduced.

Open the file in Settings under Improvement packs or share it from Files.
Check the preview before installing. Try a game whose picture setting you have
never changed, then roll back in Settings and relaunch it. Changing any signed
byte must fail verification and leave the previous pack in place.
