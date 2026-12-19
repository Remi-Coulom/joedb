#ifndef joedb_Channel_declared
#define joedb_Channel_declared

#include <stddef.h>

namespace joedb
{
 /// read_some() and write_some() return the number of bytes transferred,
 /// at most size. Implementations must throw on error or end of stream (EOF).
 ///
 /// @ingroup concurrency
 class Channel
 {
  public:
   virtual size_t write_some(const char *data, size_t size) = 0;
   virtual size_t read_some(char *data, size_t size) = 0;

   /// Write exactly size bytes or throw.
   void write(const char *data, size_t size);

   /// Read exactly size bytes or throw.
   void read(char *data, size_t size);

   virtual ~Channel();
 };
}

#endif
