#ifndef joedb_asio_Server_declared
#define joedb_asio_Server_declared

#include "joedb/error/Logger.h"
#include "joedb/error/Exception.h"
#include "joedb/journal/Buffer.h"

#include <exception>
#include <mutex>

#include <boost/asio/thread_pool.hpp>
#include <boost/asio/local/stream_protocol.hpp>
#include <boost/asio/signal_set.hpp>
#include <boost/asio/awaitable.hpp>
#include <boost/asio/strand.hpp>

namespace joedb::asio
{
 /// Superclass for asio servers
 ///
 /// @ingroup asio
 class Server: public Logger
 {
  protected:
   Logger &logger;
   const int log_level;
   void log(beman::cstring_view message) noexcept override;

   const int thread_count;
   boost::asio::thread_pool thread_pool;
   bool started;

   const std::string endpoint_path;
   boost::asio::local::stream_protocol::endpoint endpoint;
   boost::asio::local::stream_protocol::acceptor acceptor;
   boost::asio::signal_set interrupt_signals;

   /// Only failures confined to the remote peer may end a single session.
   class Session_Exception: public Exception
   {
    public:
     using Exception::Exception;
   };

   void fail(std::exception_ptr error);

   class Session: public Logger
   {
    public:
     Server &server;
     const int64_t id;
     boost::asio::local::stream_protocol::socket socket;
     boost::asio::strand<boost::asio::thread_pool::executor_type> strand;
     Buffer<13> buffer;

     boost::asio::awaitable<size_t> read_buffer(size_t offset, size_t size);
     boost::asio::awaitable<void> write_buffer();

    public:
     Session
     (
      Server &server,
      boost::asio::local::stream_protocol::socket &&socket
     );

     void log(beman::cstring_view message) noexcept override;

     virtual boost::asio::awaitable<void> run() = 0;
     virtual void cleanup() {}

     virtual ~Session();
   };

   virtual std::unique_ptr<Session> new_session
   (
    boost::asio::local::stream_protocol::socket &&socket
   ) = 0;

  private:
   int64_t session_id = 0;
   std::once_flag first_failure;
   std::exception_ptr failure;

   boost::asio::awaitable<void> listener();

  public:
   Server
   (
    Logger &logger,
    int log_level,
    int thread_count,
    std::string endpoint_path
   );


   int get_log_level() const
   {
    return log_level;
   }

   const std::string &get_endpoint_path() const
   {
    return endpoint_path;
   }

   bool is_started() const noexcept {return started;}

   void start();
   void stop();
   void join();

   void run()
   {
    start();
    join();
   }

   virtual void cleanup_after_join();

   virtual ~Server();
 };
}

#endif
