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
1. When you open the program
 * Identifies your actual processor: reads how many physical cores and logical threads are active in Windows (even if you disabled cores in BIOS or turned off SMT/Hyper-Threading), the real L3 cache size, and which instructions both the CPU and Windows support (AVX, AVX2, FMA3).
 * Sets the language automatically: opens in Portuguese, English, or Spanish based on your Windows display language.
 * Checks what your PC supports: verifies whether Windows supports Large Pages (2 MB) and inspects the real topology of both sides of the Ring Bus.
2. During the 10, 15, or 30-minute training
 * Benchmarks your actual hardware: measures memory speed and stability, L1/L2/L3 cache, RAM bandwidth, spin-wait behavior (_mm_pause()), and frequency drop under AVX2 load.
 * Finds the closest side to the graphics card (R2PCIe): runs a quick DirectX 12 probe to detect which side of the processor (Left or Right Ring) has lower GPU response latency.
 * Records patterns and prepares ready-to-use routines: tests 11 workload classes using a fixed thread pool, discards unstable results, and saves your PC's profile, a cache of pre-compiled routines for your CPU, and the config files the DLL will use later inside the app's own folder.
 * Generates optional GPU affinity (MSI): creates a .reg file to bring graphics card interrupts closer to the right cores — along with a rollback .reg file to undo it whenever you want.
3. When you launch a game and press F1
 * Anti-cheat safety check: if the game uses strict anti-cheat (EAC, BattlEye, Vanguard, Ricochet, FACEIT, or EAAC), it does not inject the DLL to avoid issues or bans.
 * Organizes the game's heaviest threads: identifies which threads are doing the heavy lifting and tells Windows (SetThreadIdealProcessor and SetThreadPriority) to keep them on separate physical cores, avoiding two heavy tasks sharing the same SMT core and preventing constant jumping between cores.
 * Applies memory settings and loads trained data: warms up pre-compiled data in the Left Ring L3 cache and reads your PC's calibrated thresholds.
 * Injects X99FPSOPT_Hook.dll into the game (without copying anything into the game folder).
4. While you are playing (with the DLL active)
 * Speeds up large memory copies without polluting L3 cache: intercepts copy calls (memcpy, memmove, RtlCopyMemory) from both the game and engine/driver DLLs. Small copies pass straight through with no delay; large copies are learned on the fly and performed with non-temporal writes (VMOVNTDQ) to avoid evicting important data from the L3 cache.
 * Cuts down unnecessary waits: intercepts NtWaitForSingleObject and Sleep. On very short waits, instead of yielding the core back to Windows and waiting to resume, it runs a calibrated pause (_mm_pause()).
 * Automatically detects frames and loading screens: hooks into DirectX (IDXGISwapChain::Present) or Vulkan (vkQueuePresentKHR) frame presentation to know exactly which thread is the main render thread and when the game is loading.
 * Separates critical work from background loading: protects the game's hot threads and keeps background threads (BackgroundLoader) on the opposite Ring while the system has headroom (< 92% load). If it saturates (≥ 92%), it automatically frees up to 2 cores from the other side to prevent stuttering.
 * Lowers memory priority for background apps (optional): with the helper tool A2_1_BackgroundMemoryLease, you can tell secondary programs that you explicitly list to use lower memory priority — never the game itself or any visible window.
5. When you press F2, Alt+Tab, or close the program
 * Undoes everything in real time: removes the DLL hooks, restores the original thread hints and priorities, and hands normal control back to Windows.
 * What it never does to your PC: does not touch the BIOS, does not change clocks or voltages, does not write to internal registers (MSR), does not disable cores or SMT, does not lock all game cores to a rigid affinity mask, does not use REALTIME priority (which can freeze mouse and keyboard input), does not install a kernel driver, and does not send any data over the internet.
