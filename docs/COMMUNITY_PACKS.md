# Community improvement packs

Anyone can write a plain JSON file ending in `.hvmp.json`. No account,
signature or publisher approval is needed. The app checks the settings but cannot
tell you who wrote the file. Review each change before installing it.

Open the file from Files or choose **Settings → Improvement packs → Open improvement pack**.
Installing replaces the active pack. Changes apply the next time a game starts.
Turn packs off to pause them or roll back to remove the pack. Neither action
changes your saved preferences. A layout you edit and save becomes your own.

## Make a pack

Copy [the sample](example.hvmp.json), replace the example game ID with the game's
bundle identifier and give the pack its own ID. Each game needs at least one setting.
Omit settings that should stay at their built-in values.

| Setting | Effect |
|---|---|
| `softwareRenderer` | Try `true` for games that draw incorrectly on the GPU. Software drawing can be slower. |
| `higherResolution` | Use `false` for native game resolution or `true` to request a higher resolution. |
| `sharp2D` | Turn sharpening on or off. |
| `controls` | Map A, B, X, Y or Stick to a pair of horizontal and vertical positions, measured from the top left of the upright game screen. Each value must be between 0.04 and 0.96. Players turn on the controller themselves. |

Use a positive integer version. Increase it when updating a pack with the same ID.
IDs can contain ASCII letters, numbers, periods, underscores and hyphens, up to
255 characters. The limit is 1,000 games and 512 KiB per pack.

Packs can change existing defaults. They cannot add missing emulator functions,
enable internet access, run scripts, provide game content or write to game saves.
