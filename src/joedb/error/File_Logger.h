#ifndef joedb_File_Logger_declared
#define joedb_File_Logger_declared

#include "joedb/error/Stream_Logger.h"
#include "joedb/journal/fstream.h"

namespace joedb
{
 namespace detail
 {
  class File_Logger_Data
  {
   protected:
    joedb::fstream ofs;

   public:
    File_Logger_Data(beman::cstring_view file_name):
     ofs(file_name.c_str(), Open_Mode::write_existing_or_create_new)
    {
     ofs.seekp(0, std::ios::end);
    }
  };
 }

 /// @ingroup error
 class File_Logger: private detail::File_Logger_Data, public Stream_Logger
 {
  private:

  public:
   File_Logger(beman::cstring_view file_name):
    File_Logger_Data(file_name),
    Stream_Logger(ofs)
   {
   }
 };
}

#endif
