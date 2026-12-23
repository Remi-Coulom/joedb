#ifndef joedb_Readonly_Client_declared
#define joedb_Readonly_Client_declared

#include "joedb/concurrency/Client.h"

namespace joedb
{
 /// Specialized client for read-only files. Construction fails if the
 /// local journal is behind the connection.
 ///
 /// This Client has no support for transactions: the connection is locked
 /// in the constructor and unlocked in the destructor. Only allowed
 /// operations are pulling from the journal, and pushing to the connection.
 ///
 /// @ingroup concurrency
 class Readonly_Client: protected Readonly_Journal, public Client
 {
  public:
   Readonly_Client(
    Abstract_File &file,
    Connection &connection = Connection::dummy,
    Content_Check content_check = Content_Check::fast,
    Recovery recovery = Recovery::none
   ):
    Readonly_Journal(Journal_Construction_Lock(file, recovery)),
    Client(*this, connection, content_check)
   {
    if (get_journal_checkpoint() < get_connection_checkpoint())
     throw Exception("joedb::Readonly_Client behind its connection");

    Client::push(get_connection_checkpoint(), Unlock_Action::keep_locked);
   }

   int64_t pull(
    std::chrono::milliseconds wait = std::chrono::milliseconds(0)
   ) override
   {
    const int64_t result = Readonly_Journal::pull();
    if (result)
     read_journal();
    return result;
   }

   int64_t push_if_ahead(int64_t until = INT64_MAX) override
   {
    pull();
    return Client::push_if_ahead(until, Unlock_Action::keep_locked);
   }

   ~Readonly_Client() override
   {
    try
    {
     connection.unlock();
    }
    catch (...)
    {
    }
   }
 };
}

#endif
