X99 FPS OPT — Experimental Topology, Thread Placement, and Background Memory Optimization for X99 V4 Processors

**Source code navigation:** see [`next/README.md`](next/README.md) for the organized source tree, build files, and tests.

> ⚠️ IMPORTANT NOTICE AND DISCLAIMER — READ BEFORE USING
>  * Experimental AI-assisted project: this mod was designed and developed with the help of artificial intelligence and is in an experimental stage.
>  * No liability for issues: the author and any contributors are not responsible for any kind of issue resulting from the use of this source code or the generated executables, including instability, performance drops, stuttering, Blue Screens of Death (BSODs), game crashes, anti-cheat bans/blocks, data loss, or system damage.
>  * Use entirely at your own risk.
> 
Project Overview
The >
Important Cautions and Limitations
 * Never allow-list critical processes with --allow: never include the game executable, anti-cheat systems, audio software/drivers, capture/streaming tools, active launchers, or essential Windows processes in A2_1_BackgroundMemoryLease.exe.
 * Use full paths with --allow: prefer "C:\Exact\Path\program.exe" instead of just program.exe to avoid hitting another executable with the same name.
 * Do not mix background policies with the game: EcoQoS and MEMORY_PRIORITY_LOW were designed exclusively for background processes, never for the foreground game.
 * Strict topology requirement (16C/32T): the project was designed specifically for 16 cores / 32 threads (1 node or 2 8+8 nodes). On other topologies, the safety gate blocks execution.
 * Hints are not execution guarantees: SetThreadIdealProcessorEx is only a suggestion to the Windows scheduler, does not enforce hard affinity, and may have no noticeable impact depending on the game engine.
 * Heuristic window detection: foreground game identification uses a fullscreen/borderless window heuristic (greater than or equal to 65% of the monitor); other fullscreen applications may be detected if they occupy that area.
 * Do not compile next/lab/ into the driver or for real-world use: code in the lab/ folder consists of isolated experiments and must not be used in production.
 * KMDF driver for isolated test environments only: if you compile the read-only driver ringbus_a1.c, do not install it on your main machine without first running Code Analysis, Static Driver Verifier, and testing in a virtual machine with Driver Verifier.
 * Back up before testing: create a Windows System Restore point before running any experimental tool.
   Legal Summary / Final Disclaimer
   This project is experimental, was created with artificial intelligence, has not been tested on physical hardware, and is distributed without warranties of any kind. The author is not responsible for any failures, damages, or issues caused by its use. Use entirely at your own risk. # ShaderCPU — X99 FPS OPT (Official R3)
> Complete guide for newcomers: written in plain English for anyone who just wants better smoothness and FPS in games, while explaining 100% of what happens under the hood, from the source code to the moment you press F1 in a match.
> 
1. What this program is (in plain words)
Think of your 10- to 22-core processor as a large kitchen full of cooks. When a game opens, Windows decides on its own where to place each game task. Sometimes it puts two heavy tasks sharing the same stove (two threads on the same physical core with SMT) or keeps moving an important task around — that causes micro-stuttering, worsens 1% lows, and can hold back FPS.
ShaderCPU — X99 FPS OPT is a standalone 64-bit Windows application (X99FPSOPT.exe) that:
 * Knows your processor inside out (reads how many cores, threads, SMT, and L3 cache are currently active).
 * Benchmarks your machine for real for 10, 15, or 30 minutes and saves a map tailored to your PC.
 * Suggests to Windows where to place the game's heaviest tasks when you press F1, without locking any core and without modifying game files.
 * Undoes everything automatically the instant you press F2, Alt+Tab (leave the game screen), or close the program.
What it DOES NOT do (safety first)
 * Does not promise "gaining +50 FPS" — real results depend on the game, GPU, and your PC's memory.
 * Does not overclock, change voltages, touch the BIOS, or write to internal processor registers (MSR).
 * Does not disable physical cores or turn off SMT (Hyper-Threading).
 * Does not lock the game's global affinity (all cores and threads remain free).
 * Does not modify .exe game files, inject DLLs, or install any hidden driver in Windows.
 * Does not use the dangerous REALTIME_PRIORITY_CLASS priority (which can freeze mouse/keyboard input).
 * Does not use the internet and does not send any data (100% offline, zero telemetry).
 * No Pairlat: this official release does not depend on legacy Pairlat calibration; it uses the new unified binary profile system (SHCP v4 + SHCP v5).
2. Requirements and compatibility
 * Operating system: Windows 10 or Windows 11 (64-bit).
 * Processor: E5-26xx v4 / E5-46xx v4 family (Broadwell-EP class) with 10 to 22 active physical cores.
   * The program rejects processors outside that range so it does not apply anything inappropriate.
   * It reads the actual active configuration in Windows (it does not assume thread count is always 2 × cores).
 * Automatic languages: as soon as it opens, the program asks Windows for your display language and translates everything automatically to:
   * Brazilian Portuguese (PT-BR)
   * English (EN-US) — used automatically if Windows is set to another unlisted language
   * Spanish (ES-ES)
   * Simplified Chinese (ZH-CN)
3. How to build the code into X99FPSOPT.exe (Step-by-step compilation)
Since you downloaded the source code as a .zip, you need to compile the program only once on your computer. It is free and takes a few minutes.
Part A — Install Visual Studio 2022 Community (first time only)
 * Go to Microsoft's official website and download Visual Studio 2022 Community (free).
 * Open the installer. When the workloads screen appears, check:
   * Desktop development with C++.
 * In the right panel, confirm that these are checked:
   * MSVC v143 - VS 2022 C++ x64/x86 build tools
   * Windows 10 SDK or Windows 11 SDK
 * Click Install and wait for it to finish.
Part B — Open and compile the project
 * Right-click the project .zip and select Extract All... to a short path without accents, for example:
   C:\ShaderCPU\


