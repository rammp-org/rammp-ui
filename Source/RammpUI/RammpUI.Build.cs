// Copyright Epic Games, Inc. All Rights Reserved.

using System;
using System.Diagnostics;
using System.IO;
using UnrealBuildTool;

public class RammpUI : ModuleRules
{
	public RammpUI(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
	
		PublicDependencyModuleNames.AddRange(new string[] { "Core", "CoreUObject", "Engine", "InputCore", "EnhancedInput", "Json" });

		PrivateDependencyModuleNames.AddRange(new string[] { "EngineSettings", "RammsUI" }); // RammsUI: IRammsCameraZoom (RammpCameraZoom), IRammsVirtualViews (RammpVirtualViews), URammsUserSettings (RammpOrbitPoint)

		// The UI streamer's link (RammpUIStreamLink): Slate's back buffer read back on the GPU
		// (RammpUIStreamCapture), the pointer applied through Slate (RammpUIStreamInput), over a local socket.
		PrivateDependencyModuleNames.AddRange(new string[] { "ApplicationCore", "Slate", "SlateCore", "RHI", "RenderCore", "Renderer", "Sockets", "Networking" });

		// The build's version is the repository's own: `git describe --tags --always --long`, e.g.
		// v0.2.3-52-g0856dde (the last tag, commits since it, and the commit). FRammpUIModule puts it in
		// UGeneralProjectSettings::ProjectVersion at startup, which is what the settings panel shows.
		string ProjectDir = Target.ProjectFile != null ? Target.ProjectFile.Directory.FullName : ModuleDirectory;
		string Version = GitDescribe(ProjectDir);
		PrivateDefinitions.Add("RAMMPUI_VERSION=\"" + Version + "\"");

		// UBT reuses its makefile while no source or rules file changed, and would keep an old version
		// through any number of commits. These are the files a commit, checkout or fetch moves, so listing
		// them reruns these rules (and rebuilds this small module) when the version changes.
		string GitDir = Path.Combine(ProjectDir, ".git");
		if (Directory.Exists(GitDir))
		{
			string Head = Path.Combine(GitDir, "HEAD");
			ExternalDependencies.Add(Head);
			try
			{
				string HeadText = File.ReadAllText(Head).Trim();
				if (HeadText.StartsWith("ref: "))
				{
					string RefFile = Path.Combine(GitDir, HeadText.Substring(5).Replace('/', Path.DirectorySeparatorChar));
					if (File.Exists(RefFile))
					{
						ExternalDependencies.Add(RefFile);
					}
				}
			}
			catch (Exception)
			{
			}
			foreach (string Name in new string[] { "packed-refs", "ORIG_HEAD", "FETCH_HEAD" })
			{
				string File_ = Path.Combine(GitDir, Name);
				if (File.Exists(File_))
				{
					ExternalDependencies.Add(File_);
				}
			}
		}

		// A tag made here (`git tag`) moves none of those: it only adds a file of its own. This file holds
		// the version these rules last saw, and is listed too. Scripts/WriteVersionStamp.ps1 (which the
		// packaging scripts run first) rewrites it whenever `git describe` changes, so a build after
		// tagging has the tag. Written here as well, so it is listed from the first build on, however
		// that build was started.
		string VersionStamp = Path.Combine(ProjectDir, "Intermediate", "RammpUIVersion.txt");
		try
		{
			string Recorded = File.Exists(VersionStamp) ? File.ReadAllText(VersionStamp).Trim() : null;
			if (!string.Equals(Recorded, Version, StringComparison.Ordinal))
			{
				System.IO.Directory.CreateDirectory(Path.GetDirectoryName(VersionStamp));
				File.WriteAllText(VersionStamp, Version); // UTF-8, as Scripts/WriteVersionStamp.ps1 writes it
			}
		}
		catch (Exception)
		{
		}
		if (File.Exists(VersionStamp))
		{
			ExternalDependencies.Add(VersionStamp);
		}
	}

	/** `git describe` of the project, or "unknown" without git or a repository (a source archive). */
	private static string GitDescribe(string Directory_)
	{
		try
		{
			ProcessStartInfo Info = new ProcessStartInfo("git", "describe --tags --always --long")
			{
				WorkingDirectory = Directory_,
				RedirectStandardOutput = true,
				RedirectStandardError = true,
				StandardOutputEncoding = System.Text.Encoding.UTF8, // as Scripts/WriteVersionStamp.ps1 reads it
				UseShellExecute = false,
				CreateNoWindow = true,
			};
			using (Process Git = Process.Start(Info))
			{
				string Output = Git.StandardOutput.ReadToEnd().Trim();
				if (Git.WaitForExit(10000) && Git.ExitCode == 0 && Output.Length > 0 && Output.IndexOfAny(new char[] { '"', '\\', '\n' }) < 0)
				{
					return Output;
				}
			}
		}
		catch (Exception)
		{
		}
		return "unknown";
	}
}
