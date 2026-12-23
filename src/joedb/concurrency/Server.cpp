#include "joedb/concurrency/Server.h"
#include "joedb/concurrency/Client.h"
#include "joedb/concurrency/protocol_version.h"
#include "joedb/journal/get_hash.h"
#include "joedb/ui/Progress_Bar.h"

#include <boost/asio/redirect_error.hpp>
#include <boost/asio/use_awaitable.hpp>

#include <cstdio>
#include <algorithm>

namespace joedb
{
 ////////////////////////////////////////////////////////////////////////////
 const std::map<char, const char *> Server::request_description
 ////////////////////////////////////////////////////////////////////////////
  {
   {'H', "get fast SHA-256 hash code"},
   {'I', "get full SHA-256 hash code"},
   {'r', "read a range of bytes"},
   {'D', "get checkpoint"},
   {'E', "lock"},
   {'F', "pull"},
   {'G', "lock_pull"},
   {'L', "lock"},
   {'M', "unlock"},
   {'N', "lock_push"},
   {'O', "push_unlock"},
   {'Q', "quit"}
  };

 ////////////////////////////////////////////////////////////////////////////
 Server::Session::Session
 ////////////////////////////////////////////////////////////////////////////
  (
   Server &server,
   boost::asio::local::stream_protocol::socket &&socket
  ):
  joedb::asio::Server::Session(server, std::move(socket)),
  timer(strand),
  lock_timeout_timer(strand)
 {
 }

 ////////////////////////////////////////////////////////////////////////////
 void Server::Session::remove_from_queue(std::deque<Session *> &queue)
 ////////////////////////////////////////////////////////////////////////////
 {
  const auto it = std::find(queue.begin(), queue.end(), this);
  if (it != queue.end())
   queue.erase(it);
 }

 ////////////////////////////////////////////////////////////////////////////
 void Server::Session::cleanup()
 ////////////////////////////////////////////////////////////////////////////
 {
  push_writer.reset();
  if (locking)
   unlock();

  remove_from_queue(get_server().lock_waiters);
  remove_from_queue(get_server().pull_waiters);
 }

 ////////////////////////////////////////////////////////////////////////////
 boost::asio::awaitable<void> Server::Session::lock()
 ////////////////////////////////////////////////////////////////////////////
 {
  if (locking)
   throw Session_Exception("error: locking an already locked session");
  else
  {
   if (!get_server().locked)
   {
    if (get_server().log_level > 2)
     log("obtained lock immediately");
   }
   else
   {
    if (get_server().log_level > 2)
     log("waiting for lock");

    // dirty, using asio::experimental::channel is probably better
    timer.expires_after(boost::asio::steady_timer::duration::max());

    get_server().lock_waiters.emplace_back(this);
    {
     boost::system::error_code ec;
     co_await timer.async_wait(
      boost::asio::redirect_error(boost::asio::use_awaitable, ec)
     );
    }
    get_server().lock_waiters.pop_front();

    if (get_server().log_level > 2)
     log("obtained lock after waiting");
   }

   get_server().locked = true;
   locking = true;
   refresh_lock_timeout();

   if (!get_server().client_lock)
   {
    if (!get_server().writable_client)
    {
     log("error: locking pull-only server");
     buffer.data[0] = 'R';
    }
    else
     get_server().client_lock.emplace(*get_server().writable_client);
   }
  }
 }

 ////////////////////////////////////////////////////////////////////////////
 void Server::Session::unlock()
 ////////////////////////////////////////////////////////////////////////////
 {
  if (locking)
  {
   if (get_server().log_level > 2)
    log("unlock");

   locking = false;
   lock_timeout_timer.cancel();

   if (get_server().lock_waiters.empty())
   {
    get_server().locked = false;
    if (get_server().client.is_shared() && get_server().client_lock)
    {
     get_server().client_lock->unlock();
     get_server().client_lock.reset();
    }
   }
   else
    get_server().lock_waiters.front()->timer.cancel();
  }
 }

 ///////////////////////////////////////////////////////////////////////////
 void Server::Session::refresh_lock_timeout()
 ///////////////////////////////////////////////////////////////////////////
 {
  if (locking && get_server().lock_timeout.count() > 0)
  {
   lock_timeout_timer.expires_after(get_server().lock_timeout);
   lock_timeout_timer.async_wait(
    [this](std::error_code error)
    {
     if (!error)
     {
      if (get_server().log_level > 2)
       log("timeout");

      if (push_writer)
      {
       push_writer.reset();
       push_status = 't';
      }

      try
      {
       unlock();
      }
      catch (...)
      {
       get_server().fail(std::current_exception());
      }
     }
    }
   );
  }
 }

 ///////////////////////////////////////////////////////////////////////////
 boost::asio::awaitable<void> Server::Session::send(Async_Reader reader)
 ///////////////////////////////////////////////////////////////////////////
 {
  log(
   "sending to client, from = " + std::to_string(reader.get_current()) +
   ", until = " + std::to_string(reader.get_end())
  );

  buffer.index = 1;
  buffer.write<int64_t>(reader.get_end());
  Progress_Bar progress_bar(reader.get_remaining(), *this);

  while (buffer.index + reader.get_remaining() > 0)
  {
   buffer.index += reader.read(
    buffer.data + buffer.index,
    buffer.size - buffer.index
   );

   if (reader.is_end_of_file())
    throw Exception("unexpected end of file");

   refresh_lock_timeout();
   co_await write_buffer();
   buffer.index = 0;

   if (get_server().log_level > 3)
    progress_bar.print_remaining(reader.get_remaining());
  }
 }

 ///////////////////////////////////////////////////////////////////////////
 boost::asio::awaitable<void> Server::Session::check_hash()
 ///////////////////////////////////////////////////////////////////////////
 {
  co_await read_buffer(1, 48);

  const auto from = buffer.read<int64_t>();
  const auto until = buffer.read<int64_t>();
  const auto hash = buffer.read<SHA_256::Hash>();

  const Readonly_Journal &journal = get_server().client.get_journal();

  if (from < until && from < journal.get_checkpoint())
  {
   if (
    from < 0 ||
    until > journal.get_checkpoint() ||
    hash != (buffer.data[0] == 'H' // ??? takes_time
              ? get_fast_hash(journal.get_file(), from, until)
              : get_full_hash(journal.get_file(), from, until))
   )
   {
    buffer.data[0] = 'h';
   }
  }

  if (get_server().log_level > 2)
  {
   log(
    "hash from = " + std::to_string(from) + ", until = " + std::to_string(until) +
    ", result = " + buffer.data[0]
   );
  }

  buffer.index = 1;
  co_await write_buffer();
 }

 ///////////////////////////////////////////////////////////////////////////
 boost::asio::awaitable<void> Server::Session::handshake()
 ///////////////////////////////////////////////////////////////////////////
 {
  co_await read_buffer(0, 13);

  if (buffer.read<std::array<char, 5>>() != Header::joedb)
   throw Session_Exception("handshake does not start by joedb");

  const int64_t client_version = buffer.read<int64_t>();
  if (get_server().log_level > 0)
   log("client_version = " + std::to_string(client_version));

  const int64_t version =
   client_version < protocol_version ? 0 : protocol_version;

  const bool writable =
   get_server().writable_client &&
   !get_server().client.is_pullonly();

  buffer.index = 5;
  buffer.write<int64_t>(version);
  buffer.write<int64_t>(id);
  buffer.write<int64_t>(get_server().client.get_journal_checkpoint());
  buffer.write<char>(writable ? 'W' : 'R');

  co_await write_buffer();
 }

 ///////////////////////////////////////////////////////////////////////////
 boost::asio::awaitable<void> Server::Session::read()
 ///////////////////////////////////////////////////////////////////////////
 {
  co_await read_buffer(1, 16);

  int64_t from = buffer.read<int64_t>();
  int64_t until = buffer.read<int64_t>();

  if (from < 0 || until < 0)
   throw Session_Exception("negative read position");
  if (until > get_server().client.get_journal_checkpoint())
   until = get_server().client.get_journal_checkpoint();
  if (from > until)
   from = until;

  co_await send(
   get_server().client.get_journal().get_async_reader(from, until)
  );
 }

 ///////////////////////////////////////////////////////////////////////////
 boost::asio::awaitable<void> Server::Session::pull
 ///////////////////////////////////////////////////////////////////////////
  (
   bool lock_before,
   bool send_data
  )
 {
  co_await read_buffer(1, 16);

  const std::chrono::milliseconds wait{buffer.read<int64_t>()};
  int64_t pull_checkpoint = buffer.read<int64_t>();

  if (pull_checkpoint < 0)
   throw Session_Exception("negative pull checkpoint");

  if (!get_server().client_lock)
   get_server().client.pull(); // ??? takes_time

  if (
   wait.count() > 0 &&
   pull_checkpoint == get_server().client.get_journal_checkpoint()
  )
  {
   if (get_server().log_level > 2)
   {
    log(
     "waiting at checkpoint = " + std::to_string(pull_checkpoint) +
     " for " + std::to_string(double(wait.count()) * 0.001) + 's'
    );
   }

   timer.expires_after(wait);

   get_server().pull_waiters.emplace_back(this);
   {
    boost::system::error_code ec;
    co_await timer.async_wait(
     boost::asio::redirect_error(boost::asio::use_awaitable, ec)
    );
   }
   remove_from_queue(get_server().pull_waiters);
  }

  if (lock_before)
   co_await lock();

  if (!send_data)
   pull_checkpoint = get_server().client.get_journal_checkpoint();

  co_await send(
   get_server().client.get_journal().get_async_tail_reader(pull_checkpoint)
  );
 }

 ///////////////////////////////////////////////////////////////////////////
 boost::asio::awaitable<void> Server::Session::push
 ///////////////////////////////////////////////////////////////////////////
  (
   bool unlock_after
  )
 {
  co_await read_buffer(1, 16);

  const int64_t from = buffer.read<int64_t>();
  const int64_t until = buffer.read<int64_t>();

  if (from < 0 || until < from)
   throw Session_Exception("invalid push range");

  if (get_server().locked && !locking)
   throw Session_Exception("trying to push while someone else is locking");
  else if (!get_server().locked)
  {
   if (get_server().log_level > 2)
    log("taking the lock for push attempt.");
   co_await lock();
  }

  const bool conflict =
   (!locking ||
    from != get_server().client.get_journal().get_checkpoint());

  push_status = buffer.data[0];
  push_writer.reset();

  if (!get_server().writable_client)
   push_status = 'R';
  else if (conflict)
   push_status = 'C';
  else if (until > from && get_server().client_lock)
   push_writer.emplace(*get_server().client_lock, until);

  if (get_server().log_level > 2)
  {
   log(
    "receiving from client, from = " + std::to_string(from) +
    ", until = " + std::to_string(until)
   );
  }

  int64_t remaining_size = until - from;
  Progress_Bar progress_bar(remaining_size, *this);

  while (remaining_size > 0)
  {
   refresh_lock_timeout();

   const size_t size = co_await read_buffer(
    0,
    size_t(std::min(remaining_size, int64_t(buffer.size)))
   );

   if (push_writer)
    push_writer->write(buffer.data, size); // ??? takes_time

   remaining_size -= int64_t(size);
   if (get_server().log_level > 3)
    progress_bar.print_remaining(remaining_size);
  }

  if (push_writer)
  {
   push_writer.reset();

   if (get_server().client.is_shared() && unlock_after)
   {
    get_server().client_lock->checkpoint_and_push_unlock();
    get_server().client_lock.reset();
   }
   else
    get_server().client_lock->checkpoint_and_push();
  }

  if (get_server().log_level > 2)
   log(std::string("done pushing, status = ") + push_status);

  if (unlock_after)
   unlock();

  for (auto *waiter: get_server().pull_waiters)
   waiter->timer.cancel();
  get_server().pull_waiters.clear();

  buffer.data[0] = push_status;
  buffer.index = 1;
  co_await write_buffer();
 }

 ///////////////////////////////////////////////////////////////////////////
 boost::asio::awaitable<void> Server::Session::run()
 ///////////////////////////////////////////////////////////////////////////
 {
  co_await handshake();

  while (true)
  {
   co_await read_buffer(0, 1);

   const char code = buffer.read<char>();

   if (server.get_log_level() > 2)
   {
    const auto i = request_description.find(code);
    if (i != request_description.end())
     log(std::string("received request ") + code + ": " + i->second);
    else
     log(std::string("unknown code: ") + code);
   }

   switch (code)
   {
    case 'H':
    case 'I':
     co_await check_hash();
     break;

    case 'r':
     co_await read();
     break;

    case 'D':
    case 'E':
    case 'F':
    case 'G':
     co_await pull(code & 1, code & 2);
     break;

    case 'M':
     unlock();
     co_await write_buffer();
     break;

    case 'N':
    case 'O':
     co_await push(code == 'O');
     break;

    case 'Q':
    default:
     co_return;
     break;
   }
  }
 }

 ////////////////////////////////////////////////////////////////////////////
 Server::Server
 ////////////////////////////////////////////////////////////////////////////
  (
   Logger &logger,
   int log_level,
   int thread_count,
   std::string endpoint_path,
   Client &client,
   std::chrono::milliseconds lock_timeout
  ):
  joedb::asio::Server(logger, log_level, thread_count, std::move(endpoint_path)),
  client(client),
  writable_client(dynamic_cast<Writable_Client *>(&client)),
  lock_timeout(lock_timeout),
  locked(false)
 {
  JOEDB_RELEASE_ASSERT(thread_count == 1);

  if (writable_client)
  {
   writable_client->push_if_ahead();
   if (!client.is_shared())
    client_lock.emplace(*writable_client);
  }
 }

 ////////////////////////////////////////////////////////////////////////////
 void Server::cleanup_after_join()
 ////////////////////////////////////////////////////////////////////////////
 {
  if (client_lock)
   client_lock->unlock();
 }

 ////////////////////////////////////////////////////////////////////////////
 Server::~Server() = default;
 ////////////////////////////////////////////////////////////////////////////
}
