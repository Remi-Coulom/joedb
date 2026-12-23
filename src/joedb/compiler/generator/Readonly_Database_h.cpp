#include "joedb/compiler/generator/Readonly_Database_h.h"
#include "joedb/compiler/nested_namespace.h"

namespace joedb::generator
{
 ////////////////////////////////////////////////////////////////////////////
 Readonly_Database_h::Readonly_Database_h
 ////////////////////////////////////////////////////////////////////////////
  (
   const Compiler_Options &options
  ):
  Generator(".", "Readonly_Database.h", options)
 {
 }

 ////////////////////////////////////////////////////////////////////////////
 void Readonly_Database_h::write(std::ostream &out)
 ////////////////////////////////////////////////////////////////////////////
 {
  namespace_include_guard_open(out, "Readonly_Database", options.get_name_space());

  out << R"RRR(
#include "Database_Writable.h"
#include "joedb/journal/File.h"

)RRR";

  namespace_open(out, options.get_name_space());

  out << R"RRR(
 /// Load a database from a read-only file
 class Readonly_Database: public Database_Writable
 {
  public:
   Readonly_Database(joedb::Readonly_Journal &journal)
   {
    initialize_with_readonly_journal(journal);
   }

   Readonly_Database(joedb::Readonly_Journal &&journal):
    Readonly_Database(journal)
   {
   }

   Readonly_Database(joedb::Abstract_File &file):
    Readonly_Database(joedb::Readonly_Journal(file))
   {
   }

   Readonly_Database(joedb::Abstract_File &&file):
    Readonly_Database(file)
   {
   }

   Readonly_Database(const char *file_name):
    Readonly_Database
    (
     joedb::File(file_name, joedb::Open_Mode::read_existing)
    )
   {
   }

   Readonly_Database(const std::string &file_name):
    Readonly_Database(file_name.c_str())
   {
   }
 };
)RRR";

  namespace_close(out, options.get_name_space());
  namespace_include_guard_close(out);
 }
}
