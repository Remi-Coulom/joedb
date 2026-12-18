#include "joedb/journal/Windows_File.h"
#include "joedb/error/Exception.h"

#include <algorithm>
#include <cctype>
#include <memory>

namespace joedb
{
 static OVERLAPPED make_overlapped(uint64_t offset)
 {
  OVERLAPPED result{};
  result.Offset = DWORD(offset);
  result.OffsetHigh = DWORD(offset >> 32);
  return result;
 }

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
 void Windows_Handle::lock(DWORD flags, int64_t start, int64_t size)
 /////////////////////////////////////////////////////////////////////////////
 {
  if (start < 0 || size < 0)
   throw Exception("Invalid file lock range");

  OVERLAPPED offset = make_overlapped(start);
  const uint64_t length = size ? uint64_t(size) : uint64_t(-1);
  if (!LockFileEx(file, flags, 0, DWORD(length), DWORD(length >> 32), &offset))
   throw_last_error(flags & LOCKFILE_EXCLUSIVE_LOCK ? "write-locking" : "read-locking", "file");
 }

 /////////////////////////////////////////////////////////////////////////////
 void Windows_Handle::shared_lock(int64_t start, int64_t size)
 /////////////////////////////////////////////////////////////////////////////
 {
  lock(0, start, size);
 }

 /////////////////////////////////////////////////////////////////////////////
 void Windows_Handle::exclusive_lock(int64_t start, int64_t size)
 /////////////////////////////////////////////////////////////////////////////
 {
  lock(LOCKFILE_EXCLUSIVE_LOCK, start, size);
 }

 /////////////////////////////////////////////////////////////////////////////
 void Windows_Handle::unlock(int64_t start, int64_t size) noexcept
 /////////////////////////////////////////////////////////////////////////////
 {
  if (start < 0 || size < 0)
   return;

  OVERLAPPED offset = make_overlapped(start);
  const uint64_t length = size ? uint64_t(size) : uint64_t(-1);
  UnlockFileEx(file, 0, DWORD(length), DWORD(length >> 32), &offset);
 }

 /////////////////////////////////////////////////////////////////////////////
 size_t Windows_Handle::pread(char* buffer, size_t size, int64_t offset) const
 /////////////////////////////////////////////////////////////////////////////
 {
  OVERLAPPED overlapped = make_overlapped(offset);

  DWORD result;

  if (ReadFile(file, buffer, size_to_dword(size), &result, &overlapped))
   return size_t(result);
  if (GetLastError() == ERROR_HANDLE_EOF)
   return 0;
  throw_last_error("reading", "file");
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
   OVERLAPPED overlapped = make_overlapped(offset + written);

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

   if (!actually_written)
    throw Exception("Could not write to file");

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
  DWORD disposition;
  switch (mode)
  {
   case Open_Mode::read_existing:
   case Open_Mode::write_existing:
    disposition = OPEN_EXISTING;
   break;

   case Open_Mode::create_new:
    disposition = CREATE_NEW;
   break;

   case Open_Mode::write_existing_or_create_new:
   case Open_Mode::shared_write:
   case Open_Mode::write_lock:
   case Open_Mode::overwrite:
    disposition = OPEN_ALWAYS;
   break;

   default:
    throw Exception("Invalid file open mode");
  }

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
   mode == Open_Mode::read_existing ? GENERIC_READ : GENERIC_READ | GENERIC_WRITE,
   FILE_SHARE_READ | FILE_SHARE_WRITE,
   disposition,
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
  // Share the handle so waiting writers can open the file before locking.
  if (mode == Open_Mode::write_lock || mode == Open_Mode::overwrite)
  {
   exclusive_lock_tail();
   if (mode == Open_Mode::overwrite)
    truncate(file_name);
  }
  else if (mode != Open_Mode::read_existing && mode != Open_Mode::shared_write)
   lock(LOCKFILE_EXCLUSIVE_LOCK | LOCKFILE_FAIL_IMMEDIATELY, last_position, 1);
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
 }

 /////////////////////////////////////////////////////////////////////////////
 Windows_Handle::~Windows_Handle()
 /////////////////////////////////////////////////////////////////////////////
 {
  CloseHandle(file);
 }
}
