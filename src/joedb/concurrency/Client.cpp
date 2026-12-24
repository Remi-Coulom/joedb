#include "joedb/concurrency/Client.h"

#include <algorithm>

namespace joedb
{
 int64_t Client::push_if_ahead(int64_t until, Unlock_Action unlock_action)
 {
  until = std::min(until, journal.get_checkpoint());
  if (until > connection_checkpoint)
   return push(until, unlock_action);
  return connection_checkpoint;
 }

 Client::~Client() = default;
}
