#include "joedb/ui/File_Parser.h"
#include "joedb/ui/open_mode_strings.h"
#include "joedb/journal/File.h"
#include "joedb/journal/Memory_File.h"
#include "joedb/journal/Interpreted_File.h"

#ifdef JOEDB_HAS_SSH
#include "joedb/journal/SFTP_File.h"
#endif

#ifdef JOEDB_HAS_CURL
#include "joedb/journal/CURL_File.h"
#endif

#ifdef JOEDB_HAS_BROTLI
#include "joedb/journal/Brotli_File.h"
#include "joedb/journal/Readonly_Brotli_File.h"
#endif

#include <cstring>
#include <iostream>

namespace joedb
{
 static bool is_open_mode_available(Open_Mode mode, bool include_shared)
 {
  return (mode != Open_Mode::shared_write || (File::lockable && include_shared)) &&
   (mode != Open_Mode::write_lock || File::lockable);
 }

 ////////////////////////////////////////////////////////////////////////////
 void File_Parser::print_help(std::ostream &out) const
 ////////////////////////////////////////////////////////////////////////////
 {
  out << "<file> is one of:\n";

  if (default_only)
  {
   out << " [interpreted] [file] <file_name>\n";
  }
  else
  {
   out << " [interpreted] [file] [--<open_mode>] <file_name>\n";
   out << " <open_mode> is one of:\n";

   for (size_t i = 0; i < open_mode_strings.size(); i++)
   {
    const Open_Mode mode = Open_Mode(i);
    if (!is_open_mode_available(mode, include_shared))
     continue;
    out << "  " << open_mode_strings[i];
    if (mode == default_open_mode)
     out << '*';
    out << '\n';
   }

   out << " memory\n";
  }

#ifdef JOEDB_HAS_SSH
  out << " sftp [--port p] [--verbosity v] <user> <host> <path>\n";
#endif

#ifdef JOEDB_HAS_CURL
  out << " curl [--verbose] <URL>\n";
#endif

#ifdef JOEDB_HAS_BROTLI
  out << " brotli ";
  if (!default_only)
   out << "[--read] ";
  out << "<file_name>\n";
#endif

#if defined(JOEDB_HAS_ASIO) || defined(JOEDB_HAS_SSH) || defined(JOEDB_HAS_WEBSOCKETS)
  if (include_server)
   out << " server (client must use a connection to a server)\n";
#endif
 }

 ////////////////////////////////////////////////////////////////////////////
 Abstract_File *File_Parser::parse(Logger &logger, Arguments &arguments)
 ////////////////////////////////////////////////////////////////////////////
 {
  if (arguments.peek("memory"))
   file.reset(new Memory_File());
  else if (arguments.peek("server"))
   file.reset();
#ifdef JOEDB_HAS_SSH
  else if (arguments.peek("sftp"))
  {
   const auto port = arguments.next_option<unsigned>("port", "p", 22);
   const auto verbosity = arguments.next_option<int>("verbosity", "v", 0);
   const beman::cstring_view user = arguments.get_next();
   const beman::cstring_view host = arguments.get_next();
   const beman::cstring_view path = arguments.get_next();

   if (arguments.missing())
    return nullptr;

   logger.log("creating ssh session");
   ssh_session.emplace(user.c_str(), host.c_str(), port, verbosity);

   logger.log("initializing sftp");
   sftp.emplace(*ssh_session);

   logger.log("opening file");
   file.reset(new SFTP_File(*sftp, path.c_str()));
  }
#endif
#ifdef JOEDB_HAS_CURL
  else if (arguments.peek("curl"))
  {
   const bool verbose = arguments.peek("--verbose");
   const beman::cstring_view url = arguments.get_next();

   if (arguments.missing())
    return nullptr;

   file.reset(new CURL_File(url.c_str(), verbose));
  }
#endif
#ifdef JOEDB_HAS_BROTLI
  else if (arguments.peek("brotli"))
  {
   bool readonly = false;

   if (default_only)
    readonly = default_open_mode == Open_Mode::read_existing;
   else if (arguments.peek("--read"))
    readonly = true;

   const beman::cstring_view file_name = arguments.get_next();

   if (arguments.missing())
    return nullptr;

   logger.log("opening brotli file");

   if (readonly)
    file.reset(new Readonly_Brotli_File(file_name.c_str()));
   else
    file.reset(new Brotli_File(file_name.c_str()));
  }
#endif
  else
  {
   const bool interpreted = arguments.peek("interpreted");
   arguments.peek("file");

   Open_Mode open_mode = default_open_mode;

   if (!default_only)
   {
    for (size_t i = 0; i < open_mode_strings.size(); i++)
    {
     const Open_Mode mode = Open_Mode(i);
     if (!is_open_mode_available(mode, include_shared))
      continue;
     const std::string option = std::string("--") + open_mode_strings[i];
     if (arguments.peek(option))
      open_mode = mode;
    }
   }

   const beman::cstring_view file_name = arguments.get_next();

   if (arguments.missing())
    return nullptr;

   logger.log
   (
    "opening local file, open_mode = " +
    std::string(open_mode_strings[size_t(open_mode)])
   );

   if (interpreted)
    file.reset(new Interpreted_File(file_name.c_str(), open_mode));
   else
    file.reset(new File(file_name.c_str(), open_mode));
  }

  logger.log("file is opened");
  return file.get();
 }
}
