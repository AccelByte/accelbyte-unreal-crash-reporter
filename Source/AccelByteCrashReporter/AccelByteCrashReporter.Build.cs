// Copyright (c) 2019-2026 AccelByte Inc. All Rights Reserved.
// This is licensed software from AccelByte Inc, for limitations
// and restrictions contact your company contract manager.

using UnrealBuildTool;
using System;
using System.IO;
using System.Reflection;
using System.Collections.Generic;

public abstract class AccelByteCrashReporterPlatform
{
    protected ReadOnlyTargetRules Target;
    protected string PluginDir;
    protected string EngineDirectoryDir;

    public AccelByteCrashReporterPlatform(ReadOnlyTargetRules inTarget, string inPluginDir, string inEngineDirectory)
    {
        Target = inTarget;
        PluginDir = inPluginDir;
        EngineDirectoryDir = inEngineDirectory;
    }

    public static AccelByteCrashReporterPlatform GetPlatformInstance(ReadOnlyTargetRules Target, string PluginDir, string inEngineDirectory)
    {
        var platformType = System.Type.GetType("AccelByteCrashReporterPlatform_" + Target.Platform.ToString());
        if (platformType == null)
        {
            throw new BuildException("AccelByteCrashReporter does not support platform " + Target.Platform.ToString());
        }
        var platformInstance = Activator.CreateInstance(platformType, Target, PluginDir, inEngineDirectory) as AccelByteCrashReporterPlatform;
        if (platformInstance == null)
        {
            throw new BuildException("Cannot instantiate AccelByteCrashReporter for platform " + Target.Platform.ToString());
        }
        return platformInstance;
    }

#if UE_4_22_OR_LATER
    public abstract List<string> GetPrivateDefinitions();
    public abstract List<string> GetPublicDefinitions();
#else
    public abstract List<string> GetDefinitions();
#endif
    public abstract List<string> GetRuntimeDependencies();
    public abstract List<string> GetDebugRuntimeDependencies();
    public abstract List<string> GetSystemRuntimeDependencies();
    public abstract Dictionary<string, string> GetMustCopyDebugRuntimeDependencies();
    public abstract Dictionary<string, string> GetMustCopySystemRuntimeDependencies();
    public abstract List<string> GetPublicAdditionalLibraries();
    public abstract List<string> GetPublicDelayLoadDLLs();
    public abstract List<string> GetPlatformSpecificPrivateDependencyModuleNames();
    public abstract List<string> GetPublicSystemIncludeDirs();
    public abstract List<string> GetPublicSystemLibraries();
    public abstract List<string> GetPrivateIncludeDirs();
    public abstract List<string> GetEngineThirdPartyPrivateStaticDependencies();
    public virtual List<string> GetPublicSystemLibraryPaths() { return new List<string>(); }
}

public class AccelByteCrashReporter : ModuleRules
{
    public AccelByteCrashReporter(ReadOnlyTargetRules Target) : base(Target)
    {
        string AccelByteCrashReporterPluginDir = Path.GetFullPath(ModuleDirectory);
        AccelByteCrashReporterPluginDir = Path.Combine(AccelByteCrashReporterPluginDir, "../../");
        AccelByteCrashReporterPlatform platformInstance = AccelByteCrashReporterPlatform.GetPlatformInstance(Target, AccelByteCrashReporterPluginDir, EngineDirectory);

        PrivatePCHHeaderFile = "Public/AccelByteCrashReporterPch.h";
        bEnableExceptions = true;
        bAllowConfidentialPlatformDefines = true;


#if UE_5_2_OR_LATER
#else
        CppStandard = CppStandardVersion.Cpp17;
#endif
#if UE_4_22_OR_LATER
        foreach(var def in platformInstance.GetPublicDefinitions())
        {
            PublicDefinitions.Add(def);
        }
        foreach(var def in platformInstance.GetPrivateDefinitions())
        {
            PrivateDefinitions.Add(def);
        }
        PCHUsage = ModuleRules.PCHUsageMode.NoSharedPCHs;
        PrivateDependencyModuleNames.AddRange(
            new string[] {
				"Core",
                "CoreUObject",
                "Engine",
                "ImageWrapper",
                "RenderCore",
                "RHI",
                "Slate",
                "SlateCore",
                "InputCore",
                "Projects",
                "HTTP",
                "Json",
                "JsonUtilities"
            }
        );
#else
        foreach (var def in platformInstance.GetDefinitions())
        {
            Definitions.Add(def);
        }
        PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
        PrivateDependencyModuleNames.AddRange(
            new string[] {
                "Core",
                "CoreUObject",
                "Engine",
                "ImageWrapper",
                "RenderCore",
                "ShaderCore",
                "RHI",
                "Slate",
                "SlateCore",
                "InputCore",
                "Projects",
                "HTTP"
            }
        );
#endif
        if (Target.bBuildEditor)
        {
            PrivateDependencyModuleNames.Add("UnrealEd");
        }

        // The ADT session ID is the AGS Flight ID, so link the AGS plugin only when the project has it.
        bool bHasAccelByteSdk = HasAccelByteSdkPlugin(Target);
        if (bHasAccelByteSdk)
        {
            PrivateDependencyModuleNames.Add("AccelByteUe4Sdk");
        }
        PrivateDefinitions.Add("BLACKBOX_WITH_ACCELBYTE_SDK=" + (bHasAccelByteSdk ? "1" : "0"));
        // The core library's C++ headers use the namespace blackbox, and ADT v1's plugin compiles the same headers
        // and defines functions in that namespace. A packaged game links both plugins into one program, so this
        // plugin compiles the name as accelbyte_crash_reporter_blackbox. Only C functions (bbx_*) cross into the
        // core DLL, so the DLL is not affected.
        PrivateDefinitions.Add("blackbox=accelbyte_crash_reporter_blackbox");
        // Uncomment the following to enable crash report only and without other functions
        // Refer to Source/AccelByteCrashReporter/Private/AccelByteCrashReporterFeatureCompileSwitches.h 
        // for the possible list of definitions and their effects
        //PrivateDefinitions.Add("BLACKBOX_SDK_MINIMAL_CRASH_REPORT_ONLY=1");

        PrivateDependencyModuleNames.AddRange(
            platformInstance.GetPlatformSpecificPrivateDependencyModuleNames().ToArray()
        );

        foreach (var path in platformInstance.GetRuntimeDependencies())
        {
            RuntimeDependencies.Add(path, StagedFileType.NonUFS);
        }
        foreach (var path in platformInstance.GetDebugRuntimeDependencies())
        {
            RuntimeDependencies.Add(path, StagedFileType.DebugNonUFS);
        }
        foreach (var path in platformInstance.GetSystemRuntimeDependencies())
        {
            RuntimeDependencies.Add(path, StagedFileType.SystemNonUFS);
        }
        foreach (KeyValuePair<string, string> paths in platformInstance.GetMustCopySystemRuntimeDependencies())
        {
            RuntimeDependencies.Add(paths.Key, paths.Value, StagedFileType.SystemNonUFS);
        }
        foreach (KeyValuePair<string, string> paths in platformInstance.GetMustCopyDebugRuntimeDependencies())
        {
            RuntimeDependencies.Add(paths.Key, paths.Value, StagedFileType.DebugNonUFS);
        }
        foreach (var path in platformInstance.GetPublicAdditionalLibraries())
        {
            PublicAdditionalLibraries.Add(path);
        }
        foreach (var dllName in platformInstance.GetPublicDelayLoadDLLs())
        {
            PublicDelayLoadDLLs.Add(dllName);
        }
        foreach (var sysLibName in platformInstance.GetPublicSystemLibraries())
        {
            PublicSystemLibraries.Add(sysLibName);
        }
        foreach (var path in platformInstance.GetPublicSystemIncludeDirs())
        {
            PublicSystemIncludePaths.Add(path);
        }
        foreach (var path in platformInstance.GetPrivateIncludeDirs())
        {
            PrivateIncludePaths.Add(path);
        }
        foreach (var libname in platformInstance.GetEngineThirdPartyPrivateStaticDependencies())
        {
            AddEngineThirdPartyPrivateStaticDependencies(Target, libname);
        }
        foreach (var path in platformInstance.GetPublicSystemLibraryPaths())
        {
            PublicSystemLibraryPaths.Add(path);
        }
    }

    private bool HasAccelByteSdkPlugin(ReadOnlyTargetRules Target)
    {
        // Platforms the AccelByteUe4Sdk module is built for; elsewhere ADT keeps its generated session ID.
        var accelByteSdkPlatforms = new HashSet<string> { "Win64", "Linux", "PS4", "PS5", "XboxOneGDK", "XSX" };
        if (!accelByteSdkPlatforms.Contains(Target.Platform.ToString()))
        {
            return false;
        }

        var searchRoots = new List<string>();
        if (Target.ProjectFile != null)
        {
            searchRoots.Add(Path.Combine(Target.ProjectFile.Directory.FullName, "Plugins"));
        }
        searchRoots.Add(Path.Combine(EngineDirectory, "Plugins", "Marketplace"));

        foreach (var root in searchRoots)
        {
            if (Directory.Exists(root)
                && Directory.GetFiles(root, "AccelByteUe4Sdk.uplugin", SearchOption.AllDirectories).Length > 0)
            {
                return true;
            }
        }
        return false;
    }
}
