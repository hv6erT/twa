# Import check for Windows 7–8.1. The program is built with Windows 10 headers, so the compiler lets
# through a call to a function the old system lacks, and Windows 7 then refuses to start the whole
# program ("entry point not found") before the program can check anything. Features of newer
# systems (VT console, X25519 in CNG, AF_UNIX) the program obtains through GetProcAddress or checks
# at run time; this check makes sure nothing newer enters the import table directly.
#
# Two lists: the libraries Windows 7 has (anything outside it is an error, including api-ms-win-*
# and ucrtbase, which Windows 7 lacks without updates), and functions of system libraries that
# appeared in Windows 8 or later and that the MinGW headers declare. The second list is incomplete
# by nature: it catches what C++ code for the console, files, network and threads actually uses.
# normaliz (NormalizeString, for the old console in talcite) is there since Vista.
set(twa_windows7_libraries
    advapi32 bcrypt comctl32 comdlg32 crypt32 dbghelp dnsapi gdi32 iphlpapi kernel32 mpr msvcrt
    mswsock ncrypt netapi32 normaliz ntdll ole32 oleaut32 powrprof psapi rpcrt4 secur32 setupapi
    shell32 shlwapi user32 userenv version winhttp wininet winmm ws2_32 wtsapi32)

set(twa_windows7_missing
    AddDllDirectory
    AdjustWindowRectExForDpi
    ClosePseudoConsole
    CopyFile2
    CreateFile2
    CreateFileMappingFromApp
    CreatePseudoConsole
    DiscardVirtualMemory
    GetAddrInfoExCancel
    GetAddrInfoExOverlappedResult
    GetCurrentPackageId
    GetCurrentThreadStackLimits
    GetDpiForSystem
    GetDpiForWindow
    GetFirmwareType
    GetOverlappedResultEx
    GetPackageFamilyName
    GetProcessMitigationPolicy
    GetSystemMetricsForDpi
    GetSystemTimePreciseAsFileTime
    GetThreadDescription
    MapViewOfFile3
    OfferVirtualMemory
    PrefetchVirtualMemory
    ReclaimVirtualMemory
    RemoveDllDirectory
    ResizePseudoConsole
    SetDefaultDllDirectories
    SetProcessDpiAwarenessContext
    SetProcessMitigationPolicy
    SetThreadDescription
    VirtualAlloc2
    VirtualAllocFromApp
    WaitOnAddress
    WakeByAddressAll
    WakeByAddressSingle)

function(twa_windows7_imports llvm build)
  set(readobj "${llvm}/bin/llvm-readobj${twa_exe}")

  # Only the programs that go into the packages are checked.
  set(programs "${build}/bin/twa.exe" "${build}/bin/twad.exe")

  foreach(program IN LISTS programs)
    if(NOT EXISTS "${program}")
      message(FATAL_ERROR "Import check: ${program} is missing.")
    endif()
  endforeach()

  set(troubles "")

  foreach(program IN LISTS programs)
    execute_process(COMMAND "${readobj}" --coff-imports "${program}" OUTPUT_VARIABLE told RESULT_VARIABLE code
                    ERROR_VARIABLE complaint)

    if(NOT code EQUAL 0)
      message(FATAL_ERROR "llvm-readobj could not read ${program}: ${complaint}")
    endif()

    get_filename_component(shown "${program}" NAME)

    string(REPLACE "\n" ";" lines "${told}")

    set(library "")

    foreach(line IN LISTS lines)
      if(line MATCHES "^ *Name: (.+)$")
        set(library "${CMAKE_MATCH_1}")
        string(TOLOWER "${library}" plain)
        string(REGEX REPLACE "\\.dll$" "" plain "${plain}")

        if(NOT plain IN_LIST twa_windows7_libraries)
          list(APPEND troubles "${shown}: library ${library}")
        endif()
      elseif(line MATCHES "^ *Symbol: ([A-Za-z0-9_@?]+)")
        if(CMAKE_MATCH_1 IN_LIST twa_windows7_missing)
          list(APPEND troubles "${shown}: ${library}!${CMAKE_MATCH_1}")
        endif()
      endif()
    endforeach()
  endforeach()

  if(troubles)
    list(JOIN troubles "\n  " listed)
    message(FATAL_ERROR "Windows 7 will not run these programs; they directly import what it lacks:\n  ${listed}\n"
                        "Such functions must be obtained through GetProcAddress.")
  endif()

  message(STATUS "Import check for Windows 7: twa.exe and twad.exe are clean.")
endfunction()
