#include "joedb/compiler/write_source_code.h"
#include "joedb/journal/fstream.h"

#include <filesystem>

namespace joedb
{
 void write_source_code
 (
  const std::string &dir_name,
  const std::string &file_name,
  const std::function<void(std::ostream &)> &write
 )
 {
  const std::string full_file_name = dir_name + "/" + file_name;
  std::filesystem::create_directories(dir_name);

  joedb::fstream out(full_file_name, Open_Mode::overwrite);
  write(out);
  out.flush();
 }
}
