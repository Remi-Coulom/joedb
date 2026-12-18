include_guard(GLOBAL)

#############################################################################
if(WIN32)
#############################################################################
 message("== win32")
 add_definitions(-D_CRT_SECURE_NO_WARNINGS)
 add_definitions(-DWIN32_LEAN_AND_MEAN)
 add_definitions(-DNOMINMAX)
 if (WINDOWS_STORE)
  add_definitions(-DWINAPI_FAMILY=WINAPI_FAMILY_APP -D_WIN32_WINNT=0x0A00)
 else()
  add_definitions(-D_WIN32_WINNT=0x0602) # Windows 8 is required for CreateFile2.
 endif()
endif()

#############################################################################
if(UNIX)
#############################################################################
 message("== unix")
 add_definitions(-D_FILE_OFFSET_BITS=64)
 if (CMAKE_CROSSCOMPILING_EMULATOR)
  # This is necessary for qemu to work, although OFD macros are defined
  add_definitions(-DJOEDB_HAS_BROKEN_POSIX_LOCKING)
  # This will be used to disable file-locking tests (don't work with qemu)
  add_definitions(-DJOEDB_NO_FILE_LOCKING)
 endif()
endif()
