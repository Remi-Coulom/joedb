#ifndef joedb_Command_Interpreter_declared
#define joedb_Command_Interpreter_declared

#include "joedb/ui/Command_Processor.h"
#include "joedb/error/Exception.h"

#include <functional>
#include <stdint.h>
#include <vector>

namespace joedb
{
 /// @ingroup ui
 class Command_Interpreter: public Command_Processor
 {
  private:
   std::vector<std::reference_wrapper<Command_Processor>> processors;
   const Command_Interpreter *parent = nullptr;
   std::string prompt_string = "joedbi";

   bool echo = true;
   bool rethrow = false;
   bool prompt = false;
   bool last_line_empty = true;

   int recursion_depth = 0;

   void after_command(
    std::ostream &out,
    int64_t line_number,
    std::string_view line,
    const Exception *exception
   ) const;

  protected:
   Status process_command(
    std::string_view command,
    std::istream &parameters,
    std::istream &in,
    std::ostream &out
   ) override;

  public:
   Command_Interpreter();
   void add_processor(Command_Processor &processor);
   void set_parent(const Command_Interpreter *new_parent);
   void set_prompt_string(std::string s) { prompt_string = std::move(s); }
   virtual void write_prompt(std::ostream &out) const;
   void write_whole_prompt(std::ostream &out) const;
   void set_echo(bool new_echo) { echo = new_echo; }
   void set_rethrow(bool new_rethrow) { rethrow = new_rethrow; }
   void set_prompt(bool new_prompt) { prompt = new_prompt; }
   void main_loop(std::istream &in, std::ostream &out);
   bool is_last_line_empty() const { return last_line_empty; }
 };
}

#endif
