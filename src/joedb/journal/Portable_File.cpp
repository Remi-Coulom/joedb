#include "joedb/journal/Portable_File.h"
#include "joedb/error/Exception.h"

namespace joedb::detail
{
 /////////////////////////////////////////////////////////////////////////////
 Portable_File_Buffer::Portable_File_Buffer
 /////////////////////////////////////////////////////////////////////////////
 (
  const char * const file_name,
  const Open_Mode mode
 )
 {
  constexpr auto in = std::ios::binary | std::ios::in;
  constexpr auto overwrite = in | std::ios::out | std::ios::trunc;
#ifdef __cpp_lib_ios_noreplace
  constexpr auto create = overwrite | std::ios::noreplace;
#else
  constexpr auto create = overwrite;
#endif

  if (mode == Open_Mode::read_existing)
   filebuf.open(file_name, in);
  else if (mode == Open_Mode::write_existing)
   filebuf.open(file_name, in | std::ios::out);
  else if (mode == Open_Mode::overwrite)
   filebuf.open(file_name, overwrite);
  else if (mode == Open_Mode::create_new)
  {
#ifndef __cpp_lib_ios_noreplace
   if (filebuf.open(file_name, in))
    throw Exception("File already exists: " + std::string(file_name));
#endif
   filebuf.open(file_name, create);
  }
  else if
  (
   mode == Open_Mode::write_existing_or_create_new ||
   mode == Open_Mode::shared_write ||
   mode == Open_Mode::write_lock
  )
  {
   filebuf.open(file_name, in | std::ios::out) ||
   filebuf.open(file_name, create);
  }
  else
  {
   throw Exception
   (
    std::string(file_name) + ": unsupported mode for Portable_File"
   );
  }

  if (!filebuf.is_open())
   throw Exception("Cannot open file: " + std::string(file_name));
 }
}
