// Copyright (c) 2019-2026 AccelByte Inc. All Rights Reserved.
// This is licensed software from AccelByte Inc, for limitations
// and restrictions contact your company contract manager.

using UnrealBuildTool;
using System;
using System.IO;
using System.Reflection;
using System.Collections.Generic;
#if UE_5_0_OR_LATER
using EpicGames.Core;
#else
using Tools.DotNETCommon;
#endif

public class AccelByteCrashReporterPlatform_Win64 : AccelByteCrashReporterPlatform
{
    public AccelByteCrashReporterPlatform_Win64(ReadOnlyTargetRules inTarget, string inPluginDir, string inEngineDirectory) : base(inTarget, inPluginDir, inEngineDirectory)
    {

    }

    // Keep in sync with AccelByteCrashReporterHelperRelativePath() in AccelByteCrashReporterPluginPath.cpp.
    private string GetHelperDirPath()
    {
        return Path.Combine(PluginDir, "Binaries/ThirdParty/AccelByteCrashReporter/Win64");
    }

    private string GetIssueReporterDirPath()
    {
        return Path.Combine(PluginDir, "Source/AccelByteCrashReporter/Issue_Reporter/x64");
    }

    private string GetDLLsDirPath()
    {
        return Path.Combine(PluginDir, "Source/AccelByteCrashReporter/DLLs/x64/Win");
    }

    private string GetLibsDirPath()
    {
        return Path.Combine(PluginDir, "Source/AccelByteCrashReporter/Libs/x64/Win");
    }

    private string GetConfigName()
    {
        // "relwithdebinfo" for blackbox release config with debug symbol
        return "relwithdebinfo/";
    }

    private bool IsReleaseCandidate()
    {
        string GameConfigPath = Path.Combine(PluginDir, "../../Config");
        if (File.Exists(GameConfigPath + "/AccelByteCrashReporter.ini"))
        {
            string EnableFieldWithSpaces = "enable = ";
            string EnableFieldWithoutSpaces = "enable=";

            foreach (string line in File.ReadLines(GameConfigPath + "/AccelByteCrashReporter.ini"))
            {
                var LowerCaseLine = line.ToLower().Trim();

                var FoundWithSpaces = LowerCaseLine.StartsWith(EnableFieldWithSpaces);
                var FoundWithoutSpaces = LowerCaseLine.StartsWith(EnableFieldWithoutSpaces);

                if (FoundWithSpaces || FoundWithoutSpaces)
                {
                    string EnableFieldString = FoundWithSpaces ? EnableFieldWithSpaces : EnableFieldWithoutSpaces;
                    var IsEnabled = LowerCaseLine.Substring(EnableFieldString.Length);

                    if (IsEnabled == "true")
                    {
                        // SDK enabled means it's NOT a release candidate
                        return false;
                    }
                    else
                    {
                        // SDK disabled means it's a release candidate
                        return true;
                    }
                }
            }
        }
        return false;
    }

    // This plugin is the AGS crash reporter, never ADT's own plugin: it reports crashes through the engine's
    // Crash Report Client, so the crash helper and the issue reporter are not shipped.
    private bool IsInsideAccelByteSdkPlugin()
    {
        return true;
    }

    // Reads an `Enable` line of a AccelByteCrashReporter.ini the way IsReleaseCandidate does. Returns false when the file
    // or the line is missing; otherwise Enabled is true only for the value "true".
    private static bool TryReadEnableFromIni(string IniPath, out bool Enabled)
    {
        Enabled = false;
        if (!File.Exists(IniPath))
        {
            return false;
        }

        string EnableFieldWithSpaces = "enable = ";
        string EnableFieldWithoutSpaces = "enable=";

        foreach (string line in File.ReadLines(IniPath))
        {
            var LowerCaseLine = line.ToLower().Trim();

            var FoundWithSpaces = LowerCaseLine.StartsWith(EnableFieldWithSpaces);
            var FoundWithoutSpaces = LowerCaseLine.StartsWith(EnableFieldWithoutSpaces);

            if (FoundWithSpaces || FoundWithoutSpaces)
            {
                string EnableFieldString = FoundWithSpaces ? EnableFieldWithSpaces : EnableFieldWithoutSpaces;
                Enabled = LowerCaseLine.Substring(EnableFieldString.Length) == "true";
                return true;
            }
        }
        return false;
    }

    // Inside the AGS plugin ADT is off unless the project turns it on, so a game package carries
    // accelbyte-crash-core.dll only when ADT is on when it is packaged (BBX-10844). ADT's own plugin and the
    // editor always keep the DLL. The project's Config/AccelByteCrashReporter.ini Enable line decides when it is set
    // (as at startup), otherwise [/Script/AccelByteCrashReporter.AccelByteCrashReporterSettings] bEnableAdt.
    private bool ShouldPackageCoreDll()
    {
        if (!IsInsideAccelByteSdkPlugin())
        {
            return true;
        }
        if (Target.Type == TargetType.Editor)
        {
            return true;
        }
        if (Target.ProjectFile == null)
        {
            Console.WriteLine("AccelByteCrashReporter: accelbyte-crash-core.dll is not packaged because the target has no project file, so whether ADT is on cannot be read.");
            return false;
        }

        bool bAdtEnabled = false;
        string ProjectIniPath = Path.Combine(Target.ProjectFile.Directory.FullName, "Config", "AccelByteCrashReporter.ini");
        if (!TryReadEnableFromIni(ProjectIniPath, out bAdtEnabled))
        {
            ConfigHierarchy EngineConfig = ConfigCache.ReadHierarchy(
                ConfigHierarchyType.Engine,
                DirectoryReference.FromFile(Target.ProjectFile),
                Target.Platform);
            if (EngineConfig == null || !EngineConfig.TryGetValue("/Script/AccelByteCrashReporter.AccelByteCrashReporterSettings", "bEnableAdt", out bAdtEnabled))
            {
                bAdtEnabled = false;
            }
        }

        if (!bAdtEnabled)
        {
            Console.WriteLine("AccelByteCrashReporter: accelbyte-crash-core.dll is not packaged because ADT is off. Set bEnableAdt=True in [/Script/AccelByteCrashReporter.AccelByteCrashReporterSettings] to package it.");
        }
        return bAdtEnabled;
    }

#if UE_4_22_OR_LATER
    // No BLACKBOX_USE_SHARED_LIBRARY: the core's functions are not imported. The module looks each one up in its own
    // DLL handle (AccelByteCrashReporterCoreApi.cpp), so no declaration is dllimport.
    public override List<string> GetPrivateDefinitions()
    {
        return new List<string>();
    }
    public override List<string> GetPublicDefinitions()
    {
        return new List<string>
        {
            "_CRT_SECURE_NO_WARNINGS"
        };
    }
#else
    public override List<string> GetDefinitions()
    {
        return new List<string>
        {
            "_CRT_SECURE_NO_WARNINGS"
        };
    }
#endif
    public override List<string> GetRuntimeDependencies()
    {
        List<string> Deps = new List<string> { };
        // Inside the AGS plugin the helper still records FPS drop video; only the issue reporter is left out.
        if (!IsReleaseCandidate() && ShouldPackageCoreDll())
        {
            Deps.Add(Path.Combine(GetHelperDirPath(), "accelbyte_crashreporter_helper.exe"));
        }
        if (!IsReleaseCandidate() && !IsInsideAccelByteSdkPlugin())
        {
            Deps.Add(Path.Combine(GetIssueReporterDirPath(), "blackbox_issue_reporter.exe"));
        }
        if (ShouldPackageCoreDll())
        {
            Deps.Add(Path.Combine(GetDLLsDirPath(), GetConfigName() + "accelbyte-crash-core.dll"));
        }
        return Deps;
    }

    public override List<string> GetDebugRuntimeDependencies()
    {
        return new List<string>();
    }

    public override List<string> GetSystemRuntimeDependencies()
    {
        return new List<string>();
    }

    public override Dictionary<string, string> GetMustCopyDebugRuntimeDependencies()
    {
        return new Dictionary<string, string>();
    }

    public override Dictionary<string, string> GetMustCopySystemRuntimeDependencies()
    {
        return new Dictionary<string, string>();
    }

    // No import library for the core DLL: the module resolves every core function itself from the DLL handle it loads
    // by path, so two plugins that each ship a core never share a core function through the linker.
    public override List<string> GetPublicAdditionalLibraries()
    {
#if UE_4_22_OR_LATER
        return new List<string>();
#else
        return new List<string>
        {
            "Shlwapi.lib"
        };
#endif
    }
    public override List<string> GetPublicSystemLibraries()
    {
#if UE_4_22_OR_LATER
        return new List<string>
        {
            "Shlwapi.lib"
        };
#else
        return new List<string>();
#endif
    }

    // Nothing is delay loaded: the module never imports from the core DLL.
    public override List<string> GetPublicDelayLoadDLLs()
    {
        return new List<string>();
    }

    public override List<string> GetPlatformSpecificPrivateDependencyModuleNames()
    {
        return new List<string>
        {
#if UE_5_0_OR_LATER
            "RHICore",
#endif
            "D3D11RHI",
            "D3D12RHI"
        };
    }

    public override List<string> GetPublicSystemIncludeDirs()
    {
        return new List<string>();
    }

    public override List<string> GetPrivateIncludeDirs()
    {
        return new List<string>
        {
            Path.Combine(EngineDirectoryDir,"Source/Runtime/D3D12RHI/Private"),
            Path.Combine(EngineDirectoryDir,"Source/Runtime/D3D12RHI/Private/Windows"),
        };
    }
    public override List<string> GetEngineThirdPartyPrivateStaticDependencies()
    {
        List<string> AccelByteCrashReporterPrivateDependencies = new List<string>()
        {
#if UE_5_0_OR_LATER
            "RHICore",
#endif
            "DX12",
            "NVAPI",
            "NVAftermath"
        };
#if UE_4_26_OR_LATER
        if (Target.bBuildEditor)
        {
            string[] UTraceDependencies = {
                "TraceLog",
                "TraceAnalysis"
            };
            AccelByteCrashReporterPrivateDependencies.AddRange(UTraceDependencies);
        }
#endif
        return AccelByteCrashReporterPrivateDependencies;
    }
}