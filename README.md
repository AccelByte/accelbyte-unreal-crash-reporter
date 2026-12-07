# AGS Crash Reporter for Unreal

AGS Crash Reporter is an Unreal Engine plugin that sends your game's crashes to AccelByte Gaming Services (AGS).

## Supported platforms

Windows (Win64).

## Supported Unreal Engine

Engine versions supported by each release. Ranges are inclusive; `latest` means the most recent [release](../../releases).

| Unreal Engine | Plugin releases |
|---|---|
| 5.7.X | `3.1.0` – latest |
| 5.8.X | `3.1.0` – latest |

## Installation

1. Download `AccelByteCrashReporter-Windows-<version>.zip` from the [release](../../releases) you want, or clone this repository at its tag.
2. Put the plugin in your project's `Plugins/AccelByteCrashReporter/` folder.
3. Configure it in `Config/DefaultEngine.ini` under `[/Script/AccelByteCrashReporter.AccelByteCrashReporterSettings]`, or in the editor under **Project Settings › Plugins › AGS Crash Reporter**.

The plugin works on its own or next to the [AccelByte Unreal SDK](https://github.com/AccelByte/accelbyte-unreal-sdk-plugin).

## Documentation

The setup and implementation guidelines are available in [our portal](https://docs.accelbyte.io/).
