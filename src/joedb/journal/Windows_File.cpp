#include "joedb/journal/Windows_File.h"
#include "joedb/error/Exception.h"

#include <algorithm>
#include <cctype>
#include <memory>

namespace joedb
{
 const std::array<DWORD, Windows_Handle::mode_count> Windows_Handle::desired_access
 {
  GENERIC_READ,
  GENERIC_READ | GENERIC_WRITE,
  GENERIC_READ | GENERIC_WRITE,
  GENERIC_READ | GENERIC_WRITE,
  GENERIC_READ | GENERIC_WRITE,
  GENERIC_READ | GENERIC_WRITE,
  GENERIC_READ | GENERIC_WRITE
 };

 const std::array<DWORD, Windows_Handle::mode_count> Windows_Handle::share_mode
 {
  FILE_SHARE_READ | FILE_SHARE_WRITE,
  FILE_SHARE_READ,
  FILE_SHARE_READ,
  FILE_SHARE_READ,
  FILE_SHARE_READ | FILE_SHARE_WRITE,
  FILE_SHARE_READ | FILE_SHARE_WRITE,
  FILE_SHARE_READ | FILE_SHARE_WRITE
 };

 const std::array<DWORD, Windows_Handle::mode_count> Windows_Handle::creation_disposition
 {
  OPEN_EXISTING,
  OPEN_EXISTING,
  CREATE_NEW,
  OPEN_ALWAYS,
  OPEN_ALWAYS,
  OPEN_ALWAYS,
  OPEN_ALWAYS
 };

 /////////////////////////////////////////////////////////////////////////////
 static DWORD size_to_dword(size_t size)
 /////////////////////////////////////////////////////////////////////////////
 {
  return DWORD(std::min(size, size_t(1ULL << 31)));
 }

 /////////////////////////////////////////////////////////////////////////////
 void Windows_Handle::throw_last_error
 /////////////////////////////////////////////////////////////////////////////
 (
  const char *action,
  const char *file_name
 )
 {
  const DWORD last_error = GetLastError();
  char *buffer = nullptr;

  const DWORD length = FormatMessageA
  (
   FORMAT_MESSAGE_ALLOCATE_BUFFER |
   FORMAT_MESSAGE_FROM_SYSTEM |
   FORMAT_MESSAGE_IGNORE_INSERTS,
   NULL,
   last_error,
   MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT),
   reinterpret_cast<LPSTR>(&buffer),
   0,
   NULL
  );

  const std::unique_ptr<char, decltype(&LocalFree)> message(buffer, LocalFree);
  std::string error;
  if (length)
   error.assign(message.get(), length);
  while (!error.empty() && std::isspace(static_cast<unsigned char>(error.back())))
   error.pop_back();
  if (error.empty())
   error = "Windows error " + std::to_string(last_error);

  throw Exception
  (
   std::string(action) + ' ' + std::string(file_name) + ": " + error
  );
 }

 /////////////////////////////////////////////////////////////////////////////
 BOOL Windows_Handle::lock(Lock_Operation op, int64_t start, int64_t size)
 /////////////////////////////////////////////////////////////////////////////
 {
  if (start < 0 || size < 0)
   return FALSE;

  ULARGE_INTEGER large_start;
  ULARGE_INTEGER large_size;

  large_start.QuadPart = uint64_t(start);
  large_size.QuadPart = size > 0 ? uint64_t(size) : uint64_t(-1);

  OVERLAPPED overlapped{};
  overlapped.Offset = large_start.u.LowPart;
  overlapped.OffsetHigh = large_start.u.HighPart;

  switch(op)
  {
   case Lock_Operation::shared_lock:
    return LockFileEx
    (
     file,
     0,
     0,
     large_size.u.LowPart,
     large_size.u.HighPart,
     &overlapped
    );
   break;

   case Lock_Operation::exclusive_lock:
    return LockFileEx
    (
     file,
     LOCKFILE_EXCLUSIVE_LOCK,
     0,
     large_size.u.LowPart,
     large_size.u.HighPart,
     &overlapped
    );
   break;

   case Lock_Operation::unlock:
    return UnlockFileEx
    (
     file,
     0,
     large_size.u.LowPart,
     large_size.u.HighPart,
     &overlapped
    );
   break;
  }

  return FALSE;
 }

 /////////////////////////////////////////////////////////////////////////////
 void Windows_Handle::shared_lock(int64_t start, int64_t size)
 /////////////////////////////////////////////////////////////////////////////
 {
  if (!lock(Lock_Operation::shared_lock, start, size))
   throw_last_error("read-locking", "file");
 }

 /////////////////////////////////////////////////////////////////////////////
 void Windows_Handle::exclusive_lock(int64_t start, int64_t size)
 /////////////////////////////////////////////////////////////////////////////
 {
  if (!lock(Lock_Operation::exclusive_lock, start, size))
   throw_last_error("write-locking", "file");
 }

 /////////////////////////////////////////////////////////////////////////////
 void Windows_Handle::unlock(int64_t start, int64_t size) noexcept
 /////////////////////////////////////////////////////////////////////////////
 {
  lock(Lock_Operation::unlock, start, size);
 }

 /////////////////////////////////////////////////////////////////////////////
 size_t Windows_Handle::pread(char* buffer, size_t size, int64_t offset) const
 /////////////////////////////////////////////////////////////////////////////
 {
  OVERLAPPED overlapped{};
  overlapped.Pointer = PVOID(offset);

  DWORD result;

  if (ReadFile(file, buffer, size_to_dword(size), &result, &overlapped))
   return size_t(result);
  else
  {
   if (GetLastError() == ERROR_HANDLE_EOF)
    return 0;
   else
    throw_last_error("reading", "file");
  }

  return 0;
 }

 /////////////////////////////////////////////////////////////////////////////
 void Windows_Handle::pwrite
 /////////////////////////////////////////////////////////////////////////////
 (
  const char* buffer,
  size_t size,
  int64_t offset
 )
 {
  size_t written = 0;

  while (written < size)
  {
   OVERLAPPED overlapped{};
   overlapped.Pointer = PVOID(offset + written);

   DWORD actually_written;

   if
   (
    !WriteFile
    (
     file,
     buffer + written,
     size_to_dword(size - written),
     &actually_written,
     &overlapped
    )
   )
   {
    throw_last_error("writing", "file");
   }

   written += actually_written;
  }
 }

 /////////////////////////////////////////////////////////////////////////////
 void Windows_Handle::sync()
 /////////////////////////////////////////////////////////////////////////////
 {
  if (FlushFileBuffers(file) == 0)
   throw_last_error("syncing", "file");
 }

 /////////////////////////////////////////////////////////////////////////////
 void Windows_Handle::truncate(const char *file_name)
 /////////////////////////////////////////////////////////////////////////////
 {
  const LARGE_INTEGER start{};
  if (!SetFilePointerEx(file, start, nullptr, FILE_BEGIN) || !SetEndOfFile(file))
   throw_last_error("truncating", file_name);
 }

 /////////////////////////////////////////////////////////////////////////////
 HANDLE Windows_Handle::open(const char *file_name, Open_Mode mode)
 /////////////////////////////////////////////////////////////////////////////
 {
  const auto index = static_cast<size_t>(mode);

  // The narrow file name uses the Windows ANSI code page.
  const int length = MultiByteToWideChar(CP_ACP, 0, file_name, -1, nullptr, 0);
  if (!length)
   throw_last_error("opening", file_name);

  std::wstring path(length, L'\0');
  if (!MultiByteToWideChar(CP_ACP, 0, file_name, -1, path.data(), length))
   throw_last_error("opening", file_name);

  const HANDLE handle = CreateFile2
  (
   path.c_str(),
   desired_access[index],
   share_mode[index],
   creation_disposition[index],
   nullptr
  );
  if (handle == INVALID_HANDLE_VALUE)
   throw_last_error("opening", file_name);
  return handle;
 }

 /////////////////////////////////////////////////////////////////////////////
 Windows_Handle::Windows_Handle(const char *file_name, const Open_Mode mode):
 /////////////////////////////////////////////////////////////////////////////
  Abstract_File(mode),
  file(open(file_name, mode))
 {
 }

 /////////////////////////////////////////////////////////////////////////////
 Windows_File::Windows_File(const char *file_name, const Open_Mode mode):
 /////////////////////////////////////////////////////////////////////////////
  Windows_Handle(file_name, mode)
 {
  if (mode == Open_Mode::write_lock || mode == Open_Mode::overwrite)
   exclusive_lock_tail();

  if (mode == Open_Mode::overwrite)
   truncate(file_name);
 }

 /////////////////////////////////////////////////////////////////////////////
 int64_t Windows_Handle::get_size() const
 /////////////////////////////////////////////////////////////////////////////
 {
  LARGE_INTEGER result;

  if (GetFileSizeEx(file, &result))
   return int64_t(result.QuadPart);
  else
   throw_last_error("getting size of", "file");

  return -1;
 }

 /////////////////////////////////////////////////////////////////////////////
 Windows_Handle::~Windows_Handle()
 /////////////////////////////////////////////////////////////////////////////
 {
  CloseHandle(file);
 }
}
