#include "joedb/journal/Memory_File.h"
#include "joedb/error/assert.h"

#include <cstring>

namespace joedb
{
 ////////////////////////////////////////////////////////////////////////////
 size_t Memory_File::pread(char *buffer, size_t size, int64_t offset) const
 ////////////////////////////////////////////////////////////////////////////
 {
  if (uint64_t(offset) >= data.size())
   return 0;
  return data.copy(buffer, size, size_t(offset));
 }

 ////////////////////////////////////////////////////////////////////////////
 void Memory_File::pwrite(const char *buffer, size_t size, int64_t offset)
 ////////////////////////////////////////////////////////////////////////////
 {
  JOEDB_DEBUG_ASSERT(offset >= 0);
  const size_t end = size_t(offset) + size;
  if (end > data.size())
   data.resize(end);
  std::memcpy(&data[size_t(offset)], buffer, size);
 }
}
