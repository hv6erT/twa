# Przegląd importów dla Windows 7–8.1. Program budujemy z nagłówkami Windows 10, więc kompilator
# przepuści wywołanie funkcji, której stary system nie ma — a Windows 7 odmówi wtedy uruchomienia
# całego programu („nie znaleziono punktu wejścia”), zanim program zdąży cokolwiek sprawdzić. Rzeczy
# z nowszych systemów (konsola VT, X25519 w CNG, AF_UNIX) program bierze przez GetProcAddress albo
# sprawdza w biegu; tutaj pilnujemy, żeby nic nowszego nie weszło do tablicy importów wprost.
#
# Dwie listy: biblioteki, które Windows 7 ma (wszystko spoza niej to błąd — także api-ms-win-*
# i ucrtbase, których 7 bez aktualizacji nie ma), i funkcje z bibliotek systemowych, które doszły
# w Windows 8 i nowszych, a które nagłówki MinGW deklarują. Druga lista jest z natury niepełna:
# łapie to, po co realnie sięga kod w C++ dla konsoli, plików, sieci i wątków.
set(twa_windows7_libraries
    advapi32 bcrypt comctl32 comdlg32 crypt32 dbghelp dnsapi gdi32 iphlpapi kernel32 mpr msvcrt
    mswsock ncrypt netapi32 ntdll ole32 oleaut32 powrprof psapi rpcrt4 secur32 setupapi shell32
    shlwapi user32 userenv version winhttp wininet winmm ws2_32 wtsapi32)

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

  # Sprawdzamy to, co idzie do paczek.
  set(programs "${build}/bin/twa.exe" "${build}/bin/twad.exe")

  foreach(program IN LISTS programs)
    if(NOT EXISTS "${program}")
      message(FATAL_ERROR "Przegląd importów: nie ma ${program}.")
    endif()
  endforeach()

  set(troubles "")

  foreach(program IN LISTS programs)
    execute_process(COMMAND "${readobj}" --coff-imports "${program}" OUTPUT_VARIABLE told RESULT_VARIABLE code
                    ERROR_VARIABLE complaint)

    if(NOT code EQUAL 0)
      message(FATAL_ERROR "llvm-readobj nie odczytał ${program}: ${complaint}")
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
          list(APPEND troubles "${shown}: biblioteka ${library}")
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
    message(FATAL_ERROR "Windows 7 nie uruchomi tych programów — importują wprost to, czego nie ma:\n  ${listed}\n"
                        "Takie funkcje trzeba brać przez GetProcAddress.")
  endif()

  message(STATUS "Przegląd importów dla Windows 7: twa.exe i twad.exe bez zastrzeżeń.")
endfunction()
