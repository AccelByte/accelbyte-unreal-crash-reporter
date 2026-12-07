// Copyright (c) 2019-2026 AccelByte Inc. All Rights Reserved.
// This is licensed software from AccelByte Inc, for limitations
// and restrictions contact your company contract manager.

#pragma once

#include "CoreMinimal.h"

// Base folder of the AccelByteCrashReporter plugin that holds this module; empty if it is not found.
FString AccelByteCrashReporterPluginBaseDir();

// Where the plugin zip ships the crash helper, relative to the plugin folder; packaged games stage it there too.
const TCHAR* AccelByteCrashReporterHelperRelativePath();

// Always true: this plugin is the AGS crash reporter, never ADT's own plugin, so it always takes the AGS code paths.
bool AccelByteCrashReporterIsInsideAccelByteSdkPlugin();

// True when ADT v1 is installed and enabled in this project (found by its plugin name).
bool AccelByteCrashReporterIsAdtV1Enabled();
