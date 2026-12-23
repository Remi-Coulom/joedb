#include "joedb/concurrency/Server.h"
#include "joedb/concurrency/Server_Connection.h"
#include "joedb/concurrency/Robust_Connection.h"
#include "joedb/concurrency/Writable_Database_Client.h"
#include "joedb/concurrency/Writable_Journal_Client.h"
#include "joedb/concurrency/Readonly_Client.h"
#include "joedb/concurrency/File_Connection.h"
#include "joedb/concurrency/Server_File.h"
#include "joedb/concurrency/Local_Connector.h"
#include "joedb/journal/Memory_File.h"
#include "joedb/journal/File.h"

#include "Test_Sequence.h"
#include "Test_Local_Channel.h"
#include "Shared_Memory_File.h"

#include "gtest/gtest.h"

#include <thread>
#include <cstdio>
#include <csignal>

#if 0
#include "joedb/error/CLog_Logger.h"
namespace joedb
{
 static CLog_Logger logger;
}
#else
namespace joedb
{
 static Logger &logger = Logger::dummy_logger;
}
#endif

namespace joedb
{
 ////////////////////////////////////////////////////////////////////////////
 class Test_Server
 ////////////////////////////////////////////////////////////////////////////
 {
  public:
   static constexpr std::string_view default_endpoint_path{"joedb_test.sock"};
   std::vector<char> data;
   Shared_Memory_File file{data};
   Writable_Journal_Client client{file};

   Server server;
   bool paused = true;

   Test_Server
   (
    std::string_view endpoint_path = default_endpoint_path,
    std::chrono::seconds lock_timeout = std::chrono::seconds{0}
   ):
    server
    {
     logger,
     100,
     1,
     std::string(endpoint_path),
     client,
     lock_timeout
    }
   {
    server.start();
   }

   void stop()
   {
    server.stop();
   }

   ~Test_Server()
   {
    try
    {
     stop();
    }
    catch(...)
    {
    }
   }
 };

 class Test_Client_Data
 {
  public:
   Test_Local_Channel channel;
   Server_Connection server_connection;

   Test_Client_Data(Abstract_File &file, Server &server):
    channel(server.get_endpoint_path()),
    server_connection(channel, logger)
   {
   }
 };

 class Test_Client:
  public Test_Client_Data,
  public Writable_Database_Client
 {
  public:
   Test_Client(Abstract_File &file, Server &server):
    Test_Client_Data(file, server),
    Writable_Database_Client(file, server_connection)
   {
   }

   Test_Client(Abstract_File &file, Test_Server &server):
    Test_Client(file, server.server)
   {
   }

   Writable_Journal &get_writable_journal()
   {
    return Writable_Database_Client_Data::data_journal;
   }
 };

 ////////////////////////////////////////////////////////////////////////////
 TEST(Server, constructor_failure)
 ////////////////////////////////////////////////////////////////////////////
 {
  class Failing_Connection: public Connection
  {
   public:
    int64_t raw_handshake(const Readonly_Journal &) override
    {
     return Header::ssize;
    }

    int64_t push
    (
     const Readonly_Journal &,
     int64_t,
     int64_t,
     Unlock_Action
    ) override
    {
     throw Exception("initial push failed");
    }
  } connection;

  Memory_File file;
  {
   Writable_Journal journal(file);
   journal.comment("ahead of connection");
   journal.soft_checkpoint();
  }

  Writable_Journal_Client client(file, connection);
  const char * const endpoint_path = "constructor_failure.sock";
  std::remove(endpoint_path);

  EXPECT_THROW
  (
   Server(logger, 0, 1, endpoint_path, client, std::chrono::milliseconds(0)),
   Exception
  );

  std::remove(endpoint_path);
 }

 ////////////////////////////////////////////////////////////////////////////
 TEST(Server, basic)
 ////////////////////////////////////////////////////////////////////////////
 {
  Test_Server server;

  //
  // Basic operation
  //
  Memory_File client_file_1;
  Memory_File client_file_2;

  {
   Test_Client client_1(client_file_1, server);
   Test_Client client_2(client_file_2, server);

   client_1.pull();

   client_1.transaction
   (
    [](const Readable &readable, Writable &writable)
    {
     writable.create_table("person");
    }
   );

   EXPECT_EQ(client_1.get_database().get_tables().size(), 1ULL);
   EXPECT_EQ(client_2.get_database().get_tables().size(), 0ULL);

   client_2.pull();

   EXPECT_EQ(client_2.get_database().get_tables().size(), 1ULL);

   client_1.transaction
   (
    [](const Readable &readable, Writable &writable)
    {
    }
   );
  }

  //
  // Reconnect after disconnection, with a good non-empty database
  //
  {
   Test_Client client_1(client_file_1, server);
  }

  //
  // Try reconnecting with a mismatched database
  //
  {
   Memory_File mismatched_file;

   {
    Writable_Journal journal(mismatched_file);
    journal.create_table("city");
    journal.soft_checkpoint();
   }

   EXPECT_THROW(Test_Client(mismatched_file, server), Content_Mismatch);
  }
 }

 ////////////////////////////////////////////////////////////////////////////
 TEST(Server, big_read)
 ////////////////////////////////////////////////////////////////////////////
 {
  const size_t read_size = 200000000UL;
  const char * const file_name = "server.joedb";
  std::remove(file_name);

  {
   File file(file_name, Open_Mode::create_new);
   Writable_Journal journal(file);
   journal.comment(std::string(read_size, 'x'));
   journal.soft_checkpoint();
  }

  File server_file(file_name, Open_Mode::read_existing);
  Readonly_Client server_client{server_file};

  Server server
  (
   logger,
   100,
   1,
   "big_read.sock",
   server_client,
   std::chrono::seconds(0)
  );

  server.start();

  {
   Test_Local_Channel channel(server.get_endpoint_path());
   Server_Connection server_connection(channel);
   Memory_File client_file;
   Writable_Journal_Client client(client_file);
   client.pull();
  }

  server.stop();
  std::remove(file_name);
 }

 ////////////////////////////////////////////////////////////////////////////
 TEST(Server, concurrent_reads)
 ////////////////////////////////////////////////////////////////////////////
 {
  Test_Server server;

  const size_t comment_size = 1 << 5;
  const size_t client_count = 64;

  //
  // First, push some data to the server
  //
  std::string comment(comment_size, 'x');
  for (size_t i = 0; i < comment_size; i++)
   comment[i] = char('a' + (i % 26));

  Memory_File reference_file;

  {
   Test_Client client(reference_file, server);

   client.transaction
   (
    [&comment](const Readable &readable, Writable &writable)
    {
     writable.comment(comment);
     writable.create_table("test_table");
    }
   );
  }

  //
  // Then create multiple clients and pull in parallel threads
  //
  std::vector<Memory_File> files(client_count);

  {
   std::vector<std::thread> threads;
   threads.reserve(client_count);

   for (size_t i = 0; i < client_count; i++)
   {
    threads.emplace_back
    (
     [&server, &file = files[i]]()
     {
      Test_Client client(file, server);
      client.pull();
     }
    );
   }

   for (auto &thread: threads)
    thread.join();
  }

  //
  // Check that we got the good database
  //
  for (size_t i = 0; i < client_count; i++)
   EXPECT_EQ(files[i].get_data(), reference_file.get_data());
 }

 ////////////////////////////////////////////////////////////////////////////
 TEST(Server, concurrent_writes)
 ////////////////////////////////////////////////////////////////////////////
 {
  Test_Server server;

  const size_t client_count = 64;

  {
   std::vector<std::thread> threads;
   threads.reserve(client_count);

   for (size_t i = 0; i < client_count; i++)
   {
    threads.emplace_back
    (
     [&server, i]()
     {
      Memory_File file;
      Test_Client client(file, server);

      client.transaction
      (
       [i](const Readable &readable, Writable &writable)
       {
        const std::string table_name = "table_" + std::to_string(i);
        writable.create_table(table_name);
       }
      );
     }
    );
   }

   for (auto &thread: threads)
    thread.join();
  }

  Readonly_Journal journal(server.file);
  Database db;
  journal.replay_log(db);
  EXPECT_EQ(db.get_tables().size(), client_count);
 }

 ////////////////////////////////////////////////////////////////////////////
 TEST(Server, multi_lock)
 ////////////////////////////////////////////////////////////////////////////
 {
  Test_Server server;

  Test_Sequence sequence;

  std::thread thread_0
  (
   [&server, &sequence]()
   {
    Memory_File client_file;
    Test_Client client(client_file, server);
    sequence.increment();

    sequence.wait_for(3);
    client.transaction([&sequence](Readable &, Writable &)
    {
     sequence.send(4);
     std::this_thread::sleep_for(std::chrono::milliseconds(100));
    });
    sequence.send(5);
   }
  );

  std::thread thread_1
  (
   [&server, &sequence]()
   {
    Memory_File client_file;
    Test_Client client(client_file, server);
    sequence.increment();

    sequence.wait_for(4);
    client.transaction([&sequence](Readable &, Writable &)
    {
     sequence.wait_for(5);
    });
   }
  );

  std::thread thread_2
  (
   [&server, &sequence]()
   {
    Memory_File client_file;
    Test_Client client(client_file, server);
    sequence.increment();

    sequence.wait_for(4);
    client.transaction([&sequence](Readable &, Writable &)
    {
     sequence.wait_for(5);
    });
   }
  );

  thread_0.join();
  thread_1.join();
  thread_2.join();
 }

 ////////////////////////////////////////////////////////////////////////////
 TEST(Server, file_write_failure_stops_server)
 ////////////////////////////////////////////////////////////////////////////
 {
  struct Write_Error {};
  class Failing_File: public Memory_File
  {
   public:
    bool fail = false;

    void pwrite(const char *data, size_t size, int64_t offset) override
    {
     if (fail)
      throw Write_Error();
     Memory_File::pwrite(data, size, offset);
    }
  } file;

  Writable_Journal_Client client(file);
  Server server(logger, 0, 1, "write_failure.sock", client, std::chrono::seconds(0));
  file.fail = true;
  server.start();
  Memory_File client_file;
  {
   Test_Client writer(client_file, server);
   EXPECT_ANY_THROW(writer.transaction([](const Readable &, Writable &w)
   {
    w.comment("test");
   }));
  }
  EXPECT_THROW(server.join(), Write_Error);
  EXPECT_FALSE(server.is_started());
 }

 ////////////////////////////////////////////////////////////////////////////
 TEST(Server, failed_push)
 ////////////////////////////////////////////////////////////////////////////
 {
  Test_Server server;

  Memory_File client_file;

  //
  // Fail during push
  //
  {
   Test_Client client(client_file, server);

   client.channel.set_fail_after_writing(1 << 16);

   try
   {
    client.transaction
    (
     [](const Readable &readable, Writable &writable)
     {
      writable.comment(std::string(1 << 18, 'x'));
     }
    );

    FAIL() << "no exception thrown";
   }
   catch (...)
   {
   }

   EXPECT_EQ(client.get_journal().get_checkpoint(), 262189);
  }

  server.stop();

  EXPECT_EQ(server.client.get_journal().get_checkpoint(), 41);

  // racy
  // EXPECT_TRUE(server.file.get_size() > 1000);

  EXPECT_TRUE(server.file.get_size() < 262189);
 }

 ////////////////////////////////////////////////////////////////////////////
 TEST(Server, conflicting_push_does_not_use_previous_writer)
 ////////////////////////////////////////////////////////////////////////////
 {
  Test_Server server;

  Memory_File client_file;
  Test_Client client(client_file, server);

  client.transaction([](const Readable &, Writable &writable)
  {
   writable.comment("first push");
  });

  {
   Memory_File other_client_file;
   Test_Client other_client(other_client_file, server);
   other_client.transaction([](const Readable &, Writable &writable)
   {
    writable.comment("advance server");
   });
  }

  const auto server_data = server.file.get_data();

  {
   Tail_Exclusive_Lock lock(client.get_writable_journal());
   client.get_writable_journal().comment("conflicting push");
   client.get_writable_journal().soft_checkpoint();
  }

  EXPECT_THROW(client.push_if_ahead(), Disconnection);
  EXPECT_EQ(server.file.get_data(), server_data);
 }

 ////////////////////////////////////////////////////////////////////////////
 TEST(Server, push_timeout)
 ////////////////////////////////////////////////////////////////////////////
 {
  Test_Server server
  (
   Test_Server::default_endpoint_path,
   std::chrono::seconds(1)
  );

  Memory_File client_file;
  Test_Client client(client_file, server);

  client.channel.set_fail_after_writing(1 << 16);
  client.channel.set_failure_is_timeout(true);

  try
  {
   client.transaction
   (
    [](const Readable &readable, Writable &writable)
    {
     writable.comment(std::string(1 << 18, 'x'));
    }
   );

   FAIL() << "no exception thrown";
  }
  catch (...)
  {
  }

  server.stop();
 }

 ////////////////////////////////////////////////////////////////////////////
 TEST(Server, lock_timeout)
 ////////////////////////////////////////////////////////////////////////////
 {
  Test_Server server
  (
   Test_Server::default_endpoint_path,
   std::chrono::seconds(1)
  );
  Memory_File client_file;
  Test_Client client(client_file, server);
  client.transaction([](Readable &, Writable &){
   std::this_thread::sleep_for(std::chrono::seconds(2));
  });
 }

 ////////////////////////////////////////////////////////////////////////////
 TEST(Server, ping)
 ////////////////////////////////////////////////////////////////////////////
 {
  Test_Server server;
  Memory_File client_file;
  Test_Client client(client_file, server);
  client.server_connection.ping();
 }

 ////////////////////////////////////////////////////////////////////////////
 TEST(Server, unlock_at_disconnection)
 ////////////////////////////////////////////////////////////////////////////
 {
  Test_Server server;
  Memory_File client_file;
  Writable_Journal journal(client_file);
  {
   Test_Client client(client_file, server);
   client.server_connection.pull
   (
    Lock_Action::lock_before,
    Data_Transfer::with_data,
    journal
   );
  }
  {
   Test_Client client(client_file, server);
   client.server_connection.pull
   (
    Lock_Action::lock_before,
    Data_Transfer::with_data,
    journal
   );
  }
 }

 ////////////////////////////////////////////////////////////////////////////
 TEST(Server, conflict)
 ////////////////////////////////////////////////////////////////////////////
 {
  Test_Server server;

  Memory_File client_file_0;
  Memory_File client_file_1;

  Test_Client client_0(client_file_0, server);
  Test_Client client_1(client_file_1, server);

  client_0.get_writable_journal().create_table("person");
  client_0.get_writable_journal().soft_checkpoint();

  client_1.get_writable_journal().create_table("person");
  client_1.get_writable_journal().soft_checkpoint();

  client_0.push_unlock();
  EXPECT_ANY_THROW(client_1.push_unlock());
 }

 ////////////////////////////////////////////////////////////////////////////
 TEST(Server, shared)
 ////////////////////////////////////////////////////////////////////////////
 {
  Test_Server server;

  Memory_File client_file;
  Test_Client client(client_file, server);

  Shared_Memory_File file{server.data};
  Writable_Database_Client shared_client{file};

  client.transaction
  (
   [](const Readable &readable, Writable &writable)
   {
    writable.create_table("person");
   }
  );

  EXPECT_EQ(shared_client.get_database().get_tables().size(), 0UL);
  shared_client.pull();
  EXPECT_EQ(shared_client.get_database().get_tables().size(), 1UL);

  shared_client.transaction
  (
   [](const Readable &readable, Writable &writable)
   {
    writable.create_table("city");
   }
  );

  EXPECT_EQ(client.get_database().get_tables().size(), 1UL);
  client.pull();
  EXPECT_EQ(client.get_database().get_tables().size(), 2UL);
 }

 ////////////////////////////////////////////////////////////////////////////
 TEST(Server, double_lock)
 ////////////////////////////////////////////////////////////////////////////
 {
  Test_Server server;

  Memory_File client_file;
  Test_Client client(client_file, server);

  Writable_Journal journal(client_file);

  client.server_connection.pull
  (
   Lock_Action::lock_before,
   Data_Transfer::with_data,
   journal
  );

  EXPECT_ANY_THROW
  (
   client.server_connection.pull
   (
    Lock_Action::lock_before,
    Data_Transfer::with_data,
    journal
   );
  );
 }

 ////////////////////////////////////////////////////////////////////////////
 TEST(Server, unexpected_command)
 ////////////////////////////////////////////////////////////////////////////
 {
  Test_Server server;
  Memory_File client_file;
  Test_Client client(client_file, server);
  client.channel.write("!", 1);
 }

 ////////////////////////////////////////////////////////////////////////////
 TEST(Server, bad_handshake)
 ////////////////////////////////////////////////////////////////////////////
 {
  Test_Server server;
  {
   Test_Local_Channel channel(server.server.get_endpoint_path());
   channel.write("abcdefghijklm", 13);
  }
  {
   Test_Local_Channel channel(server.server.get_endpoint_path());
   channel.write("jbcdefghijklm", 13);
  }
  {
   Test_Local_Channel channel(server.server.get_endpoint_path());
   channel.write("jocdefghijklm", 13);
  }
  {
   Test_Local_Channel channel(server.server.get_endpoint_path());
   channel.write("joexefghijklm", 13);
  }
  {
   Test_Local_Channel channel(server.server.get_endpoint_path());
   channel.write("joedefghijklm", 13);
  }
  {
   Test_Local_Channel channel(server.server.get_endpoint_path());
   channel.write("joedbfghijklm", 13);
  }
  {
   Test_Local_Channel channel(server.server.get_endpoint_path());
   channel.write("joedb", 5);
  }
  Memory_File file;
  Test_Client client(file, server);
  client.server_connection.ping();
 }

 ////////////////////////////////////////////////////////////////////////////
 TEST(Server, push_if_ahead)
 ////////////////////////////////////////////////////////////////////////////
 {
  Memory_File file;
  Memory_File connection_file;

  {
   Writable_Journal journal(file);
   journal.comment("Hello");
   journal.soft_checkpoint();
  }

  File_Connection connection(connection_file);
  Writable_Journal_Client client{file, connection};

  EXPECT_TRUE(file.get_size() > connection_file.get_size());

  Server server
  {
   logger,
   100,
   1,
   std::string(Test_Server::default_endpoint_path),
   client,
   std::chrono::seconds(0)
  };

  server.start();
  server.stop();

  EXPECT_EQ(file.get_size(), connection_file.get_size());
 }

 ////////////////////////////////////////////////////////////////////////////
 TEST(Server, hard_checkpoint_after_push)
 ////////////////////////////////////////////////////////////////////////////
 {
  Memory_File file;
  Writable_Database_Client client(file);
  // Start with a soft checkpoint ahead of the last hard checkpoint.
  client.transaction([](const Readable &, Writable &w) {w.comment("initial");});
  client.set_hard_checkpoint(true);

  Server server{logger, 100, 1, "hard_checkpoint.sock", client, std::chrono::seconds(0)};
  server.start();

  Memory_File client_file;
  {
   Test_Client writer(client_file, server);
   writer.transaction([](const Readable &, Writable &w) {w.create_table("person");});
  }
  server.stop();

  const int64_t pushed = Readonly_Journal(client_file).get_checkpoint();
  ASSERT_EQ(client.get_database().get_tables().size(), 1ULL);
  EXPECT_EQ(client.get_database().get_tables().begin()->second, "person");
  Readonly_Journal reopened(file);
  EXPECT_EQ(reopened.get_checkpoint(), pushed);
  EXPECT_EQ(reopened.get_hard_checkpoint(), pushed);
 }

 ////////////////////////////////////////////////////////////////////////////
 TEST(Server, synchronous_backup)
 ////////////////////////////////////////////////////////////////////////////
 {
  Test_Server backup_server;

  Memory_File file;
  Test_Local_Channel channel(backup_server.server.get_endpoint_path());
  Server_Connection backup_server_connection(channel);
  Writable_Journal_Client backup_client(file, backup_server_connection);

  Server server
  {
   logger,
   100,
   1,
   "another_server.sock",
   backup_client,
   std::chrono::seconds(0)
  };

  server.start();

  {
   Memory_File client_file;
   Test_Client test_client(client_file, server);

   test_client.pull();
   test_client.pull();
   test_client.pull();

   test_client.transaction
   (
    [](const Readable &readable, Writable &writable)
    {
     writable.create_table("person");
    }
   );

   {
    Readonly_Journal journal(backup_server.file);
    Database db;
    journal.replay_log(db);
    EXPECT_EQ(db.get_tables().size(), 1UL);
    EXPECT_EQ(db.get_tables().begin()->second, "person");
   }
   {
    Readonly_Journal journal(file);
    Database db;
    journal.replay_log(db);
    EXPECT_EQ(db.get_tables().size(), 1UL);
    EXPECT_EQ(db.get_tables().begin()->second, "person");
   }
   {
    Readonly_Journal journal(client_file);
    Database db;
    journal.replay_log(db);
    EXPECT_EQ(db.get_tables().size(), 1UL);
    EXPECT_EQ(db.get_tables().begin()->second, "person");
   }
  }

  server.stop();
 }

 ////////////////////////////////////////////////////////////////////////////
 TEST(Server, signal)
 ////////////////////////////////////////////////////////////////////////////
 {
  Test_Server server;
  std::raise(SIGINT);
  server.server.join();
 }

 ////////////////////////////////////////////////////////////////////////////
 TEST(Server, content_mismatch_bug)
 ////////////////////////////////////////////////////////////////////////////
 {
  Test_Server server;

  Memory_File file;

  {
   Writable_Journal journal(file);
   for (int i = 1000000; --i >= 0;)
    journal.timestamp(i);
   journal.soft_checkpoint();
  }

  {
   Test_Client client(file, server);
   client.push_unlock();
  }

  {
   Test_Client client(file, server);
   client.push_unlock();
  }
 }

 ////////////////////////////////////////////////////////////////////////////
 TEST(Server, pull_queue)
 ////////////////////////////////////////////////////////////////////////////
 {
  Test_Sequence sequence;

  Test_Server server;

  std::thread thread([&server, &sequence]()
  {
   try
   {
    Memory_File file;
    Test_Client client(file, server);
    client.pull();
    sequence.send(1);
    client.pull(std::chrono::milliseconds(100000));
    sequence.send(2);
   }
   catch(...)
   {
   }
  });

  sequence.wait_for(1);
  std::this_thread::sleep_for(std::chrono::milliseconds(100));
  EXPECT_EQ(1, sequence.get());

  Memory_File file;
  Test_Client client(file, server);
  client.transaction
  (
   [](const Readable &readable, Writable &writable)
   {
    writable.comment("hello");
   }
  );

  sequence.wait_for(2);
  thread.join();
 }

 ////////////////////////////////////////////////////////////////////////////
 TEST(Server, pull_bug)
 ////////////////////////////////////////////////////////////////////////////
 {
  Test_Sequence sequence;

  Test_Server server;

  std::thread thread([&server, &sequence]()
  {
   try
   {
    Memory_File file;
    Test_Client client(file, server);
    client.pull(std::chrono::milliseconds(1));
    sequence.send(1);
    sequence.wait_for(2);
    client.pull(std::chrono::milliseconds(1));
    client.pull(std::chrono::milliseconds(1));
    sequence.send(3);
   }
   catch(...)
   {
    sequence.send(4);
   }
  });

  sequence.wait_for(1);

  Memory_File file;
  Test_Client client(file, server);
  client.transaction
  (
   [](const Readable &readable, Writable &writable)
   {
    writable.comment("hello");
   }
  );

  sequence.send(2);
  thread.join();
  EXPECT_EQ(sequence.get(), 3);
 }

 ////////////////////////////////////////////////////////////////////////////
 TEST(Server, hash_check_ranges)
 ////////////////////////////////////////////////////////////////////////////
 {
  Test_Server server;
  Memory_File file;
  Test_Client client(file, server);
  client.transaction([](const Readable &, Writable &writable)
  {
   writable.comment("server data");
  });
  const int64_t checkpoint = client.get_journal_checkpoint();

  struct Range
  {
   int64_t from;
   int64_t until;
   bool accepted;
  };

  for (const char request: {'H', 'I'})
  {
   for (const Range range:
   {
    Range{-1, checkpoint, false},
    // Empty and reversed ranges are accepted unchecked.
    Range{-1, -1, true},
    Range{Header::ssize, -1, true},
    Range{checkpoint - 1, checkpoint - 2, true},
    Range{Header::ssize, Header::ssize, true},
    Range{Header::ssize, checkpoint + 1, false},
    Range{Header::ssize, checkpoint, false}, // Deliberately wrong hash.
    // Ranges starting at or beyond the checkpoint are accepted unchecked.
    Range{checkpoint, -1, true},
    Range{checkpoint + 1, checkpoint, true},
    Range{checkpoint, checkpoint + 1, true},
    Range{checkpoint + 1, checkpoint + 2, true}
   })
   {
    SCOPED_TRACE(request);
    SCOPED_TRACE(range.from);
    SCOPED_TRACE(range.until);
    Buffer<6> buffer;
    buffer.index = 0;
    buffer.write(request);
    buffer.write(range.from);
    buffer.write(range.until);
    buffer.write(std::array<char, 32>{});
    client.channel.write(buffer.data, buffer.index);
    client.channel.read(buffer.data, 1);
    EXPECT_EQ(buffer.data[0], range.accepted ? request : 'h');
   }
  }
 }

 ////////////////////////////////////////////////////////////////////////////
 TEST(Server, local_changes_when_shared)
 ////////////////////////////////////////////////////////////////////////////
 {
  for (const bool robust: {false, true})
  {
   for (const auto content_check: {Content_Check::fast, Content_Check::full})
   {
    for (int operation = 0; operation < 3; ++operation)
    {
     SCOPED_TRACE(robust);
     SCOPED_TRACE(int(content_check));
     SCOPED_TRACE(operation);

     Test_Server server;
     Local_Connector connector(server.server.get_endpoint_path());
     std::unique_ptr<Channel> channel;
     std::unique_ptr<Connection> connection;
     if (robust)
      connection = std::make_unique<Robust_Connection>(connector, logger);
     else
     {
      channel = connector.new_channel();
      connection = std::make_unique<Server_Connection>(*channel, logger);
     }

     Memory_File file(Open_Mode::shared_write);
     Writable_Journal_Client local_client(file);
     Writable_Journal_Client client(file, *connection, content_check);

     client.transaction([](Writable_Journal &journal)
     {
      journal.comment("common data");
     });

     local_client.transaction([](Writable_Journal &journal)
     {
      journal.comment("local change");
     });
     const int64_t local_checkpoint = local_client.get_journal_checkpoint();

     // Each operation must accept data appended by another local client.
     if (operation == 0)
      EXPECT_NO_THROW(client.pull());
     else if (operation == 1)
      EXPECT_NO_THROW(client.transaction([](Writable_Journal &journal) {}));
     else
      EXPECT_NO_THROW(Client_Lock(client).unlock());

     EXPECT_EQ(client.get_journal_checkpoint(), local_checkpoint);
     EXPECT_NO_THROW(client.push_if_ahead());
     EXPECT_EQ(client.get_connection_checkpoint(), local_checkpoint);

     Memory_File remote_file;
     Test_Client remote_client(remote_file, server);
     remote_client.pull();
     EXPECT_EQ(remote_client.get_journal_checkpoint(), local_checkpoint);
     EXPECT_TRUE(client.get_journal().get_file().equal_to
     (
      remote_file, Header::ssize, local_checkpoint
     ));
    }
   }
  }
 }

 ////////////////////////////////////////////////////////////////////////////
 TEST(Server, conflict_when_shared)
 ////////////////////////////////////////////////////////////////////////////
 {
  for (const bool robust: {false, true})
  {
   for (const auto content_check: {Content_Check::fast, Content_Check::full})
   {
    SCOPED_TRACE(robust);
    SCOPED_TRACE(int(content_check));

    Test_Server server;
    Local_Connector connector(server.server.get_endpoint_path());
    std::array<std::unique_ptr<Channel>, 3> channels;
    std::array<std::unique_ptr<Connection>, 3> connections;

    for (size_t i = 0; i < connections.size(); ++i)
    {
     if (robust)
      connections[i] = std::make_unique<Robust_Connection>(connector, logger);
     else
     {
      channels[i] = connector.new_channel();
      connections[i] = std::make_unique<Server_Connection>(*channels[i], logger);
     }
    }

    Memory_File file(Open_Mode::shared_write);
    Writable_Journal_Client local_client(file);
    Writable_Journal_Client client(file, *connections[0], content_check);
    Writable_Journal_Client transaction_client(file, *connections[1], content_check);
    Writable_Journal_Client lock_client(file, *connections[2], content_check);

    local_client.transaction([](Writable_Journal &journal)
    {
     journal.comment("local change");
    });

    // A conflict requires overlapping changes on the server as well.
    Memory_File remote_file;
    Test_Client remote_client(remote_file, server);
    remote_client.transaction([](const Readable &, Writable &writable)
    {
     writable.comment("other change");
    });

    EXPECT_THROW(client.pull(), Content_Mismatch);
    EXPECT_THROW
    (
     transaction_client.transaction([](Writable_Journal &journal) {}),
     Content_Mismatch
    );
    EXPECT_THROW(Client_Lock(lock_client).unlock(), Content_Mismatch);
   }
  }
 }

 ////////////////////////////////////////////////////////////////////////////
 TEST(Server, robust_single_handshake)
 ////////////////////////////////////////////////////////////////////////////
 {
  Test_Server server;
  Local_Connector connector(server.server.get_endpoint_path());
  Robust_Connection connection(connector, logger);
  Memory_File file;
  Writable_Journal_Client client(file, connection);
  EXPECT_THROW(connection.handshake(client.get_journal(), Content_Check::fast), Disconnection);
  Memory_File other_file;
  EXPECT_THROW(Writable_Journal_Client(other_file, connection), Disconnection);
  EXPECT_NO_THROW(client.pull());
 }

 ////////////////////////////////////////////////////////////////////////////
 TEST(Server, robust_reconnect_checkpoint)
 ////////////////////////////////////////////////////////////////////////////
 {
  class Disconnectable_Channel: public Local_Channel
  {
   public:
    using Local_Channel::Local_Channel;
    void disconnect() {socket.close();}
  };

  class Reconnecting_Connector: public Connector
  {
   public:
    std::string endpoint;
    mutable Disconnectable_Channel *channel = nullptr;
    mutable size_t connections = 0;

    std::unique_ptr<Channel> new_channel() const override
    {
     ++connections;
     auto result = std::make_unique<Disconnectable_Channel>(endpoint);
     channel = result.get();
     return result;
    }
  };

  for (const bool server_file: {false, true})
  {
   for (const bool rollback: {false, true})
   {
    SCOPED_TRACE(server_file);
    SCOPED_TRACE(rollback);
    Test_Server live_server("robust_live.sock");
    Test_Server rollback_server("robust_rollback.sock");
    Memory_File writer_file;
    Test_Client writer(writer_file, live_server);
    const auto append = [&]()
    {
     writer.transaction([](const Readable &, Writable &writable)
     {
      writable.comment("server progress");
     });
    };
    Reconnecting_Connector connector;
    connector.endpoint = live_server.server.get_endpoint_path();
    Memory_File file;
    Writable_Journal journal(file);
    std::unique_ptr<Robust_Connection> connection;
    if (server_file)
    {
     append();
     // Standalone Server_File must also detect rollback, without a Client.
     connection = std::make_unique<Server_File>(connector, logger);
    }
    else
    {
     connection = std::make_unique<Robust_Connection>(connector, logger);
     connection->handshake(journal, Content_Check::none);
     append();
     // Compare against the latest checkpoint, not just the initial one.
     EXPECT_GT(connection->pull
     (
      Lock_Action::no_locking, Data_Transfer::with_data,
      journal, std::chrono::milliseconds(0)
     ), Header::ssize);
    }

    if (rollback)
     connector.endpoint = rollback_server.server.get_endpoint_path();
    connector.channel->disconnect();
    if (rollback)
     EXPECT_THROW(connection->ping(), Disconnection);
    else
     EXPECT_NO_THROW(connection->ping());
    EXPECT_EQ(connector.connections, 2);
   }
  }
 }

 ////////////////////////////////////////////////////////////////////////////
 TEST(Server, robust_reconnect_content_check)
 {
  class Disconnectable_Channel: public Local_Channel
  {
   public:
    using Local_Channel::Local_Channel;
    void disconnect() {socket.close();}
  };

  class Reconnecting_Connector: public Connector
  {
   public:
    std::string endpoint;
    mutable Disconnectable_Channel *channel = nullptr;

    std::unique_ptr<Channel> new_channel() const override
    {
     auto result = std::make_unique<Disconnectable_Channel>(endpoint);
     channel = result.get();
     return result;
    }
  };

  for (const auto check: {Content_Check::unknown, Content_Check::none,
   Content_Check::fast, Content_Check::full})
  {
   SCOPED_TRACE(int(check));
   Test_Server server;
   server.client.transaction([](Writable_Journal &journal)
   {
    journal.comment("remote");
   });
   Memory_File file;
   Writable_Journal journal(file);
   journal.comment("client");
   journal.soft_checkpoint();

   Reconnecting_Connector connector;
   connector.endpoint = server.server.get_endpoint_path();
   Robust_Connection connection(connector, logger);
   EXPECT_EQ(connection.raw_handshake(journal), journal.get_checkpoint());

   if (check != Content_Check::unknown)
   {
    // Even an empty-range check must remember the policy for reconnects.
    EXPECT_NO_THROW(connection.check_matching_content
    (
     journal, check, journal.get_checkpoint(), journal.get_checkpoint()
    ));
   }

   connector.channel->disconnect();
   if (check == Content_Check::unknown || check == Content_Check::none)
    EXPECT_NO_THROW(connection.ping());
   else
    EXPECT_THROW(connection.ping(), Content_Mismatch);
  }
 }

 ////////////////////////////////////////////////////////////////////////////
 TEST(Server, blob)
 ////////////////////////////////////////////////////////////////////////////
 {
  Test_Server server;

  Blob blob;

  {
   Memory_File file;
   Test_Client client(file, server);
   client.transaction([&blob](const Readable &, Writable &writable)
   {
    blob = writable.write_blob("glouglou");
   });
  }

  Blob blob2;

  {
   Local_Connector connector(server.server.get_endpoint_path());
   Server_File file(connector);
   EXPECT_EQ(file.read_blob(blob), "glouglou");
   EXPECT_EQ(file.read_blob(blob), "glouglou");

   {
    Test_Client client(file, server);
    client.transaction([&blob2](const Readable &, Writable &writable)
    {
     blob2 = writable.write_blob("glagla");
    });
   }
  }

  {
   Local_Connector connector(server.server.get_endpoint_path());
   Server_File file(connector);
   EXPECT_EQ(file.read_blob(blob), "glouglou");
   EXPECT_EQ(file.read_blob(blob2), "glagla");
  }

  {
   Local_Connector connector(server.server.get_endpoint_path());
   Server_File file(connector);

   try
   {
    file.read_blob(Blob{1, 1234});
    FAIL() << "This should have failed";
   }
   catch (const std::exception &e)
   {
    EXPECT_EQ(e.what(), std::string("Trying to read past the end of file"));
   }
  }

  {
   Local_Connector connector(server.server.get_endpoint_path());
   Server_File file(connector);

   try
   {
    file.read_blob(Blob{123456789, 123});
    FAIL() << "This should have failed";
   }
   catch (const std::exception &e)
   {
    EXPECT_EQ(e.what(), std::string("Trying to read past the end of file"));
   }
  }

  {
   Local_Connector connector(server.server.get_endpoint_path());
   Server_File file(connector);
   EXPECT_EQ(file.read_blob(blob), "glouglou");
   EXPECT_EQ(file.read_blob(blob2), "glagla");
  }
 }

 ////////////////////////////////////////////////////////////////////////////
 TEST(Server, Server_File)
 ////////////////////////////////////////////////////////////////////////////
 {
  Test_Server server;
  Local_Connector connector(server.server.get_endpoint_path());
  Server_File file(connector);
  Writable_Journal_Client client(file, file);

  const auto blob = client.transaction([](Writable_Journal &journal)
  {
   return journal.write_blob("blob_test");
  });

  EXPECT_EQ(file.read_blob(blob), "blob_test");
 }

 ////////////////////////////////////////////////////////////////////////////
 TEST(Server, Server_File_pull)
 ////////////////////////////////////////////////////////////////////////////
 {
  Test_Server server;
  Local_Connector connector(server.server.get_endpoint_path());
  Server_File file(connector);
  Writable_Journal_Client client(file, file);

  const auto blob = client.transaction([](Writable_Journal &journal)
  {
   return journal.write_blob("blob_test");
  });

  EXPECT_EQ(file.read_blob(blob), "blob_test");

  EXPECT_EQ(client.get_journal_checkpoint(), 52);
  EXPECT_EQ(client.get_connection_checkpoint(), 52);

  Blob x_blob;

  {
   Memory_File x_file;
   Test_Client x_client(x_file, server);
   x_blob = x_client.transaction([](Readable &readable, Writable &writable)
   {
    return writable.write_blob("another one");
   });
  }

  EXPECT_EQ(client.get_journal_checkpoint(), 52);
  EXPECT_EQ(client.get_connection_checkpoint(), 52);

  EXPECT_ANY_THROW(file.read_blob(x_blob));
  client.pull();
  EXPECT_EQ(file.read_blob(x_blob), "another one");

  EXPECT_EQ(client.get_journal_checkpoint(), 65);
  EXPECT_EQ(client.get_connection_checkpoint(), 65);
 }

 ////////////////////////////////////////////////////////////////////////////
 TEST(Server, shared_abort)
 ////////////////////////////////////////////////////////////////////////////
 {
  Test_Server server;
  EXPECT_TRUE(server.client.is_shared());

  Memory_File file;
  Test_Client client(file, server);

  try
  {
   client.transaction([](Readable &readable, Writable &writable)
   {
    throw Exception("aborted transaction");
   });
  }
  catch (...)
  {
  }

  server.stop();
  EXPECT_FALSE(server.server.has_client_lock());
 }

 ////////////////////////////////////////////////////////////////////////////
 TEST(Server, pull_waiters)
 ////////////////////////////////////////////////////////////////////////////
 {
  Test_Server server;

  Memory_File file;

  {
   Test_Client client(file, server);
   client.pull(std::chrono::milliseconds(1));
  }

  {
   Test_Client client(file, server);
   client.transaction([](Readable &readable, Writable &writable)
   {
    writable.comment("Hello");
   });
  }
 }
}
