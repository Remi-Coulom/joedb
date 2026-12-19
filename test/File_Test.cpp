#include "joedb/journal/File.h"
#include "joedb/journal/Memory_File.h"
#include "joedb/journal/Readonly_Memory_File.h"
#include "joedb/journal/Portable_File.h"
#include "joedb/journal/File_Buffer.h"

#include "Test_Sequence.h"
#include "Test_File.h"

#include "gtest/gtest.h"

#include <random>
#include <cstdio>
#include <cstring>
#include <future>
#include <thread>
#include <chrono>
#include <stdexcept>
#include <string_view>

using namespace joedb;

static const uint64_t joedb_magic = 0x0000620165646A6FULL;

TEST(File, truncated_source_copy_and_comparison)
{
 Memory_File source;
 source.get_data() = "abc";
 Memory_File destination;
 destination.get_data() = "abcdef";
 EXPECT_THROW(source.copy_to(destination, 0, 4), Exception);
 EXPECT_THROW(source.equal_to(destination, 0, 4), Exception);
 EXPECT_FALSE(destination.equal_to(source, 0, 6));
 EXPECT_EQ(destination.get_data(), "abcdef");
}

TEST(File, memory_file_ranges)
{
 Memory_File file;
 file.get_data() = "abc";
#if !defined(NDEBUG) || defined(JOEDB_FUZZING)
 EXPECT_THROW(file.pwrite("x", 1, -1), Assertion_Failure);
#endif
 const auto max_size = int64_t(file.get_data().max_size());
 EXPECT_THROW(file.pwrite("x", 1, max_size), std::length_error);
 EXPECT_EQ(file.get_data(), "abc");

 Readonly_Memory_File readonly(file.get_data());
 char byte = 0;
 const int64_t offset = int64_t(1) << 32;
 EXPECT_EQ(file.pread(&byte, 1, offset), 0);
 EXPECT_THROW(readonly.full_pread(&byte, 1, offset), Exception);
}

TEST(File, blob_bounds)
{
 Memory_File file;
 file.get_data() = "abcdef";
 EXPECT_EQ(file.read_blob(Blob(1, 3), 3), "bcd");
 EXPECT_EQ(file.read_blob(Blob(6, 0), 0), "");
 EXPECT_THROW(file.read_blob(Blob(-1, 0)), Exception);
 EXPECT_THROW(file.read_blob(Blob(0, -1)), Exception);
 EXPECT_THROW(file.read_blob(Blob(0, 4), 3), Exception);
 EXPECT_THROW(file.read_blob(Blob(4, 3)), Exception);
}

#ifdef JOEDB_FILE_IS_POSIX_FILE
TEST(File, invalid_descriptor_reports_system_errors)
{
 File file(-1, Open_Mode::write_existing);
 char data = 0;
 EXPECT_THROW(file.pread(&data, 1, 0), Exception);
 EXPECT_THROW(file.pwrite(&data, 1, 0), Exception);
 EXPECT_THROW(file.get_size(), Exception);
 EXPECT_THROW(file.shared_lock(0, 1), Exception);
 EXPECT_THROW(file.exclusive_lock(0, 1), Exception);
 EXPECT_THROW(file.sync(), Exception);
 EXPECT_THROW(file.datasync(), Exception);
 EXPECT_NO_THROW(file.unlock(0, 1));
}
#endif

/////////////////////////////////////////////////////////////////////////////
TEST(File, full_pread)
/////////////////////////////////////////////////////////////////////////////
{
 Test_File file;
 file.get_data() = "ABCD";
 char buffer[4] = {};

 EXPECT_NO_THROW(file.full_pread(buffer, sizeof(buffer), 0));
 EXPECT_EQ(std::string_view(buffer, 4), "ABCD");

 EXPECT_ANY_THROW(file.full_pread(buffer, sizeof(buffer), 1));
}

/////////////////////////////////////////////////////////////////////////////
TEST(File, equal_to_identical_files_with_short_reads)
/////////////////////////////////////////////////////////////////////////////
{
 Memory_File file;
 Test_File short_read_file;
 file.get_data() = short_read_file.get_data() = "ABCD";

 EXPECT_TRUE(file.equal_to(short_read_file, 0, file.get_size()));
 EXPECT_TRUE(short_read_file.equal_to(file, 0, file.get_size()));
}

/////////////////////////////////////////////////////////////////////////////
TEST(File, equal_to_different_files_with_short_reads)
/////////////////////////////////////////////////////////////////////////////
{
 Memory_File file;
 Test_File short_read_file;
 file.get_data() = "AAAA";
 short_read_file.get_data() = "ABCD";

 EXPECT_FALSE(file.equal_to(short_read_file, 0, file.get_size()));
 EXPECT_FALSE(short_read_file.equal_to(file, 0, file.get_size()));
}

class File_Test: public::testing::Test
{
 protected:
  void SetUp() override
  {
   TearDown();

   File file("existing.tmp", Open_Mode::create_new);
   File_Buffer file_buffer(file);
   file_buffer.write<uint64_t>(joedb_magic);
   file_buffer.write<bool>(false);
   file_buffer.write<bool>(true);
   file_buffer.flush();
  }

  void TearDown() override
  {
   std::remove("locked.tmp");
   std::remove("existing.tmp");
   std::remove("new.tmp");
  }
};

/////////////////////////////////////////////////////////////////////////////
#ifdef JOEDB_FILE_IS_WINDOWS_FILE
TEST_F(File_Test, write_error_includes_file_name)
{
 File file(std::string("existing.tmp"), Open_Mode::read_existing);
 try
 {
  file.pwrite("x", 1, 0);
  FAIL() << "Writing to a read-only file should throw";
 }
 catch (const Exception &e)
 {
  EXPECT_EQ(std::string_view(e.what()).find("writing existing.tmp:"), 0u)
   << e.what();
 }
}
#endif

TEST_F(File_Test, read_beyond_four_gibibytes)
{
 File file("existing.tmp", Open_Mode::read_existing);
 char byte = 0;
 EXPECT_EQ(file.pread(&byte, 1, int64_t(1) << 32), 0);
}

TEST_F(File_Test, open_failure)
{
 EXPECT_ANY_THROW
 (
  File file("not_existing.tmp", Open_Mode::read_existing)
 );

 EXPECT_ANY_THROW
 (
  File file("not_existing.tmp", Open_Mode::write_existing)
 );

 EXPECT_ANY_THROW
 (
  File file("existing.tmp", Open_Mode::create_new)
 );
}

/////////////////////////////////////////////////////////////////////////////
TEST_F(File_Test, open_lock)
{
 if (!joedb::File::lockable || joedb::File::has_broken_posix_locking)
  GTEST_SKIP();

 {
  File locked_file_1("locked.tmp", Open_Mode::create_new);
  File_Buffer file_buffer(locked_file_1);
  file_buffer.write<int>(1234);
  file_buffer.flush();

  EXPECT_ANY_THROW
  (
   File locked_file_2("locked.tmp", Open_Mode::write_existing)
  );
 }
 {
  File locked_file_1("locked.tmp", Open_Mode::write_existing);

  EXPECT_ANY_THROW
  (
   File locked_file_2("locked.tmp", Open_Mode::write_existing)
  );
 }
}

/////////////////////////////////////////////////////////////////////////////
TEST_F(File_Test, write_locked)
{
 if (!joedb::File::lockable || joedb::File::has_broken_posix_locking)
  GTEST_SKIP();

 File locked_file("locked.tmp", Open_Mode::write_lock);
 EXPECT_ANY_THROW(File("locked.tmp", Open_Mode::write_existing));
}

/////////////////////////////////////////////////////////////////////////////
TEST_F(File_Test, shared_write_can_open_with_existing_writer)
{
 if (!File::lockable || File::has_broken_posix_locking)
  GTEST_SKIP();

 File writer("existing.tmp", Open_Mode::write_existing);
 File shared("existing.tmp", Open_Mode::shared_write);
 EXPECT_TRUE(shared.is_shared());
}

TEST_F(File_Test, write_lock_waits_for_existing_writer)
{
 if (!File::lockable || File::has_broken_posix_locking)
  GTEST_SKIP();

 Test_Sequence sequence;
 std::future<void> waiting;
 {
  File writer("existing.tmp", Open_Mode::write_existing);
  waiting = std::async(std::launch::async, [&sequence]()
  {
   sequence.send(1);
   File file("existing.tmp", Open_Mode::write_lock);
  });
  sequence.wait_for(1);
  EXPECT_EQ(waiting.wait_for(std::chrono::milliseconds(100)),
   std::future_status::timeout);
 }
 waiting.get();
}

TEST_F(File_Test, overwrite_waits_before_truncating)
{
 if (!File::lockable || File::has_broken_posix_locking)
  GTEST_SKIP();

 Test_Sequence sequence;
 std::future<int64_t> overwritten_size;
 {
  File locked_file("existing.tmp", Open_Mode::write_lock);
  const int64_t original_size = locked_file.get_size();

  overwritten_size = std::async(std::launch::async, [&sequence]()
  {
   sequence.send(1);
   File file("existing.tmp", Open_Mode::overwrite);
   return file.get_size();
  });

  sequence.wait_for(1);
  EXPECT_EQ(overwritten_size.wait_for(std::chrono::milliseconds(100)),
   std::future_status::timeout);
  EXPECT_EQ(locked_file.get_size(), original_size);
 }
 EXPECT_EQ(overwritten_size.get(), 0);
}

/////////////////////////////////////////////////////////////////////////////
TEST_F(File_Test, lock_head_and_tail)
{
 if (!joedb::File::lockable)
  GTEST_SKIP();

 File file("locked.tmp", Open_Mode::shared_write);
 file.exclusive_lock_head();
 file.exclusive_lock_tail();
 file.unlock_tail();
 file.unlock_head();
 file.exclusive_lock_tail();
 file.exclusive_lock_head();
 file.unlock_head();
 file.unlock_tail();
}

/////////////////////////////////////////////////////////////////////////////
TEST_F(File_Test, shared_lock_head)
{
 if (!joedb::File::lockable)
  GTEST_SKIP();

 File file_1("locked.tmp", Open_Mode::shared_write);
 File file_2("locked.tmp", Open_Mode::shared_write);
 file_1.shared_lock_head();
 file_2.shared_lock_head();
 file_1.unlock_head();
 file_2.unlock_head();
}

#if 1 // This tests causes valgrind to hang
/////////////////////////////////////////////////////////////////////////////
TEST_F(File_Test, partial_exclusive_lock)
{
 if (!joedb::File::lockable || joedb::File::has_broken_posix_locking)
  GTEST_SKIP();

 File file_1("locked.tmp", Open_Mode::shared_write);
 File file_2("locked.tmp", Open_Mode::shared_write);
 file_1.exclusive_lock(0, 4);
 file_2.exclusive_lock(4, 4);

 Test_Sequence sequence;

 std::thread thread([&file_2, &sequence]()
 {
  sequence.send(1);
  file_2.exclusive_lock(0, 4);
  sequence.send(2);
 });

 sequence.wait_for(1);
 std::this_thread::sleep_for(std::chrono::seconds(1));
 EXPECT_EQ(sequence.get(), 1);
 file_1.unlock(0, 4);
 sequence.wait_for(2);
 thread.join();
}
#endif

/////////////////////////////////////////////////////////////////////////////
TEST_F(File_Test, reopen_locked)
{
 if (!joedb::File::lockable)
  GTEST_SKIP();

 { File("new.tmp", Open_Mode::create_new); }
 { File("new.tmp", Open_Mode::write_lock); }
 { File("new.tmp", Open_Mode::write_existing); }
 { File("new.tmp", Open_Mode::write_lock); }
 { File("new.tmp", Open_Mode::write_existing); }
 { File("new.tmp", Open_Mode::write_lock); }
 { File("new.tmp", Open_Mode::write_existing); }
}

/////////////////////////////////////////////////////////////////////////////
TEST_F(File_Test, is_shared)
{
 if (!joedb::File::lockable)
  GTEST_SKIP();

 File file("new.tmp", Open_Mode::shared_write);
 EXPECT_TRUE(file.is_shared());
}

/////////////////////////////////////////////////////////////////////////////
TEST_F(File_Test, read_locked)
{
 if (!joedb::File::lockable)
  GTEST_SKIP();

 File locked_file("locked.tmp", Open_Mode::write_lock);
 File readonly_file("locked.tmp", Open_Mode::read_existing);
}

/////////////////////////////////////////////////////////////////////////////
TEST_F(File_Test, share_locked)
{
 if (!joedb::File::lockable)
  GTEST_SKIP();

 File locked_file("locked.tmp", Open_Mode::write_lock);
 File shared_file("locked.tmp", Open_Mode::shared_write);
}

/////////////////////////////////////////////////////////////////////////////
TEST_F(File_Test, partial_shared_lock)
{
 if (!joedb::File::lockable)
  GTEST_SKIP();

 File file_1("locked.tmp", Open_Mode::shared_write);
 File file_2("locked.tmp", Open_Mode::shared_write);
 file_1.shared_lock(0, 4);
 file_1.exclusive_lock(4, 4);
 file_2.shared_lock(0, 4);
}

#ifdef JOEDB_FILE_IS_POSIX_FILE
/////////////////////////////////////////////////////////////////////////////
TEST_F(File_Test, read_locked_area)
{
 File file_1("locked.tmp", Open_Mode::shared_write);
 file_1.exclusive_lock(0, 4);
 {
  File_Buffer file_buffer(file_1);
  file_buffer.write<int>(1234);
  file_buffer.flush();
 }

 File file_2("locked.tmp", Open_Mode::read_existing);
 {
  File_Buffer file_buffer(file_2);
  EXPECT_EQ(file_buffer.read<int32_t>(), 1234);
 }

 // Note: this works in Wine, but not in Windows
	// Windows fails with: The process cannot access the file because another
 // process has locked a portion of the file.
}
#endif

#if 0
#ifdef JOEDB_FILE_IS_POSIX_FILE
/////////////////////////////////////////////////////////////////////////////
TEST(File, no_space_left)
{
 const char * const file_name = "small_disk/test.joedb";
 const size_t max_size = 196605;

 using Test_File = joedb::Posix_File;
// using Test_File = joedb::Portable_File;

 {
  std::remove(file_name);
  Test_File file(file_name, Open_Mode::create_new);
  std::string s(max_size, 'x');
  file.write_string(s);
  file.flush();
 }

 {
  std::remove(file_name);
  Test_File file(file_name, Open_Mode::create_new);
  std::string s(max_size, 'x');
  file.write_string(s);
  file.flush();
  file.write<int32_t>(1234);
  EXPECT_ANY_THROW(file.flush());
 }
}
#endif
#endif

/////////////////////////////////////////////////////////////////////////////
TEST_F(File_Test, open_success)
{
 {
  File file("existing.tmp", Open_Mode::read_existing);
  EXPECT_TRUE(file.is_readonly());
  EXPECT_FALSE(file.is_shared());
 }

 {
  std::remove("new.tmp");
  File new_file("new.tmp", Open_Mode::create_new);
  EXPECT_FALSE(new_file.is_readonly());
  EXPECT_FALSE(new_file.is_shared());
 }

 {
  std::remove("new.tmp");
  File new_file("new.tmp", Open_Mode::write_existing_or_create_new);
  EXPECT_FALSE(new_file.is_readonly());
  EXPECT_FALSE(new_file.is_shared());
 }

 {
  File new_file("new.tmp", Open_Mode::write_existing_or_create_new);
  EXPECT_FALSE(new_file.is_readonly());
  EXPECT_FALSE(new_file.is_shared());
 }

 {
  File new_file("locked.tmp", Open_Mode::overwrite);
  EXPECT_EQ(new_file.get_size(), 0);
 }
}

/////////////////////////////////////////////////////////////////////////////
TEST_F(File_Test, read_existing)
{
 File existing("existing.tmp", Open_Mode::read_existing);
 File_Buffer file_buffer(existing);
 EXPECT_EQ(file_buffer.read<uint64_t>(), joedb_magic);
 EXPECT_EQ(file_buffer.read<bool>(), false);
 EXPECT_EQ(file_buffer.read<bool>(), true);
}

/////////////////////////////////////////////////////////////////////////////
TEST_F(File_Test, long_consecutive_read_and_writes)
/////////////////////////////////////////////////////////////////////////////
{
 const int64_t N = 1000000;

 std::remove("new.tmp");
 File file("new.tmp", Open_Mode::create_new);
 File_Buffer file_buffer(file);

 for (int64_t i = 0; i < N; i++)
  file_buffer.write<int64_t>(i);

 file_buffer.set_position(0);
 for (int64_t i = 0; i < N; i++)
 {
  const int64_t x = file_buffer.read<int64_t>();
  EXPECT_EQ(i, x);
 }
}

/////////////////////////////////////////////////////////////////////////////
TEST_F(File_Test, read_write_integer_joedb_magic)
{
 {
  std::remove("new.tmp");
  File new_file("new.tmp", Open_Mode::create_new);
  File_Buffer file_buffer(new_file);
  file_buffer.write<uint64_t>(joedb_magic);
  file_buffer.set_position(0);
  EXPECT_EQ(joedb_magic, file_buffer.read<uint64_t>());
 }
}

/////////////////////////////////////////////////////////////////////////////
TEST_F(File_Test, read_write_integer_compact_joedb_magic)
{
 {
  std::remove("new.tmp");
  File new_file("new.tmp", Open_Mode::create_new);
  File_Buffer file_buffer(new_file);
  file_buffer.compact_write<uint64_t>(joedb_magic);
  file_buffer.set_position(0);
  EXPECT_EQ(joedb_magic, file_buffer.compact_read<uint64_t>());
 }
}

/////////////////////////////////////////////////////////////////////////////
TEST_F(File_Test, read_write_integer_loop)
{
#if 0
 std::random_device rd; // not supported by valgrind
 std::mt19937_64 gen(rd());
#else
 std::mt19937_64 gen(0);
#endif
 const int N = 1000;

 {
  std::remove("new.tmp");
  File new_file("new.tmp", Open_Mode::create_new);
  File_Buffer file_buffer(new_file);
  for (int i = 0; i < N; i++)
  {
   uint16_t value = uint16_t(gen() & 0x1fff);
   file_buffer.set_position(i);
   file_buffer.compact_write<uint16_t>(value);
   file_buffer.set_position(i);
   EXPECT_EQ(value, file_buffer.compact_read<uint16_t>());
  }
 }
 {
  std::remove("new.tmp");
  File new_file("new.tmp", Open_Mode::create_new);
  File_Buffer file_buffer(new_file);
  for (int i = 0; i < N; i++)
  {
   uint32_t value = uint32_t(gen() & 0x1fffffff);
   file_buffer.set_position(i);
   file_buffer.compact_write<uint32_t>(value);
   file_buffer.set_position(i);
   EXPECT_EQ(value, file_buffer.compact_read<uint32_t>());
  }
 }
 {
  std::remove("new.tmp");
  File new_file("new.tmp", Open_Mode::create_new);
  File_Buffer file_buffer(new_file);
  for (int i = 0; i < N; i++)
  {
   uint64_t value = uint64_t(gen()) & 0x1fffffffffffffffULL;
   file_buffer.set_position(i);
   file_buffer.compact_write<uint64_t>(value);
   file_buffer.set_position(i);
   EXPECT_EQ(value, file_buffer.compact_read<uint64_t>());
  }
 }
}

/////////////////////////////////////////////////////////////////////////////
TEST_F(File_Test, read_write_string)
{
 std::remove("new.tmp");
 File new_file("new.tmp", Open_Mode::create_new);
 File_Buffer file_buffer(new_file);
 const std::string s("joedb!!!");
 file_buffer.write_string(s);
 file_buffer.set_position(0);
 EXPECT_EQ(file_buffer.read_string(), s);
}

/////////////////////////////////////////////////////////////////////////////
TEST_F(File_Test, position_test)
{
 std::remove("new.tmp");
 File file("new.tmp", Open_Mode::create_new);
 File_Buffer file_buffer(file);
 EXPECT_EQ(0LL, file_buffer.get_position());

// That test was not correct
// https://en.cppreference.com/w/cpp/io/c/fseek
// "POSIX allows seeking beyond the existing end of file..."
// file_buffer.set_position(size_t(-1));
// EXPECT_EQ(0LL, file_buffer.get_position());

 const int64_t N = 100;
 for (int i = N; --i >= 0;)
  file_buffer.write<uint8_t>('x');
 EXPECT_EQ(N, file_buffer.get_position());

 const int64_t pos = 12;
 file_buffer.set_position(pos);
 EXPECT_EQ(pos, file_buffer.get_position());

 const uint8_t x = file_buffer.read<uint8_t>();
 EXPECT_EQ('x', x);
 EXPECT_EQ(pos + 1, file_buffer.get_position());

 file_buffer.set_position(N + 2);
 EXPECT_EQ(N + 2, file_buffer.get_position());
 file_buffer.write<uint8_t>('x');
 file_buffer.set_position(N + 1);
 const uint8_t c = file_buffer.read<uint8_t>();
 EXPECT_EQ(0, c);
 EXPECT_EQ(N + 2, file_buffer.get_position());
}

/////////////////////////////////////////////////////////////////////////////
TEST_F(File_Test, eof)
{
 std::remove("new.tmp");
 File file("new.tmp", Open_Mode::create_new);
 File_Buffer file_buffer(file);

 EXPECT_ANY_THROW(file_buffer.read<uint8_t>());

 file_buffer.set_position(0);
 const int N = 100000;
 for (int i = N; --i >= 0;)
  file_buffer.write<uint8_t>('x');

 file_buffer.set_position(N - 1);

 uint8_t c = file_buffer.read<uint8_t>();
 EXPECT_EQ('x', c);

 EXPECT_ANY_THROW(file_buffer.read<uint8_t>());
}

/////////////////////////////////////////////////////////////////////////////
TEST_F(File_Test, flush)
/////////////////////////////////////////////////////////////////////////////
{
 File file1("new.tmp", Open_Mode::create_new);
 File_Buffer file1_buffer(file1);
 file1_buffer.write<int32_t>(1234);
 file1_buffer.flush();

 File file2("new.tmp", Open_Mode::read_existing);
 File_Buffer file2_buffer(file2);
 file2_buffer.set_position(0);
 EXPECT_EQ(1234, file2_buffer.read<int32_t>());

 file1_buffer.set_position(0);
 file1_buffer.write<int32_t>(5678);
 file1_buffer.flush();

 file2_buffer.set_position(0);
 EXPECT_EQ(5678, file2_buffer.read<int32_t>());
}

/////////////////////////////////////////////////////////////////////////////
TEST_F(File_Test, double_pread)
/////////////////////////////////////////////////////////////////////////////
{
 File file1("new.tmp", Open_Mode::create_new);
 File file2("new.tmp", Open_Mode::read_existing);

 File_Buffer file1_buffer(file1);

 file1_buffer.set_position(0);
 file1_buffer.write<int32_t>(1234);
 file1_buffer.flush();

 {
  int32_t value;
  file2.full_pread((char *)&value, sizeof(int32_t), 0);
  EXPECT_EQ(1234, value);
 }

 file1_buffer.set_position(0);
 file1_buffer.write<int32_t>(5678);
 file1_buffer.flush();

 {
  int32_t value;
  file2.pread((char *)&value, sizeof(int32_t), 0);
  EXPECT_EQ(5678, value);
 }
}

/////////////////////////////////////////////////////////////////////////////
static void perf(size_t size)
/////////////////////////////////////////////////////////////////////////////
{
 File file("new.tmp", Open_Mode::create_new);
 File_Buffer file_buffer(file);
 const size_t total_size = 10000000;
 const int N = int(total_size / (size + 1));
 std::string s(size, ' ');

 for (int i = N; --i >= 0;)
  file_buffer.write_string(s);

 file_buffer.flush();
}

TEST_F(File_Test, write_data_perf100000) {perf(100000);}
TEST_F(File_Test, write_data_perf10000) {perf(10000);}
TEST_F(File_Test, write_data_perf1000) {perf(1000);}
TEST_F(File_Test, write_data_perf100) {perf(100);}
TEST_F(File_Test, write_data_perf10) {perf(10);}
TEST_F(File_Test, write_data_perf5) {perf(5);}
TEST_F(File_Test, write_data_perf4) {perf(4);}
TEST_F(File_Test, write_data_perf3) {perf(3);}
TEST_F(File_Test, write_data_perf2) {perf(2);}
TEST_F(File_Test, write_data_perf1) {perf(1);}
TEST_F(File_Test, write_data_perf0) {perf(0);}

/////////////////////////////////////////////////////////////////////////////
TEST(File, write_data)
/////////////////////////////////////////////////////////////////////////////
{
 std::string input;
 input.resize(10000);
 std::mt19937_64 gen(0);

 for (size_t i = 0; i < input.size(); i++)
  input[i] = char(gen());

 for (size_t n = 1; n <= input.size(); n++)
 {
  Memory_File file;
  File_Buffer file_buffer(file);

  size_t offset = size_t(gen()) & 0x7ffULL;
  file_buffer.write_data(&input[1], offset);
  file_buffer.write_data(&input[0], n);
  file_buffer.set_position(int64_t(offset));
  std::string output(n, 0);
  file_buffer.read_data(&output[0], n);
  ASSERT_EQ(0, std::memcmp(&input[0], &output[0], n)) << "n = " << n;
 }
}

/////////////////////////////////////////////////////////////////////////////
TEST(File, portable)
/////////////////////////////////////////////////////////////////////////////
{
 std::remove("test.joedb");

 EXPECT_ANY_THROW
 (
  joedb::Portable_File("test.joedb", joedb::Open_Mode::read_existing)
 );

 EXPECT_ANY_THROW
 (
  joedb::Portable_File("test.joedb", joedb::Open_Mode::write_existing);
 );

 EXPECT_NO_THROW
 (
  joedb::Portable_File file
  (
   "test.joedb",
   joedb::Open_Mode::write_existing_or_create_new
  );
  File_Buffer file_buffer(file);
  file_buffer.write<int32_t>(1234);
  file_buffer.flush();
 );

 {
  joedb::Portable_File file
  (
   "test.joedb",
   joedb::Open_Mode::write_existing_or_create_new
  );
  File_Buffer file_buffer(file);
  file_buffer.write<int32_t>(5678);
  file_buffer.set_position(0);
  EXPECT_EQ(file_buffer.read<int32_t>(), 5678);
 }

 EXPECT_ANY_THROW
 (
  joedb::Portable_File("test.joedb", joedb::Open_Mode::create_new)
 );

 {
  Portable_File file("test.joedb", Open_Mode::read_existing);
  File_Buffer file_buffer(file);
  EXPECT_EQ(file_buffer.read<int32_t>(), 5678);
 }

 EXPECT_NO_THROW
 (
  joedb::Portable_File("test.joedb", joedb::Open_Mode::write_existing);
 );

 EXPECT_NO_THROW
 (
  joedb::Portable_File("test.joedb", joedb::Open_Mode::shared_write)
 );

 EXPECT_NO_THROW
 (
  joedb::Portable_File("test.joedb", joedb::Open_Mode::write_lock)
 );

 {
  Portable_File file("test.joedb", Open_Mode::overwrite);
  EXPECT_EQ(file.get_size(), 0);
 }

 std::remove("test.joedb");
}

TEST(File, sync)
{
 std::remove("test.joedb");
 joedb::File file("test.joedb", joedb::Open_Mode::create_new);
 joedb::File_Buffer file_buffer(file);
 for (int i = 10; --i >= 0;)
 {
  file_buffer.write<int>(42);
  file_buffer.flush();
  file.sync();
 }
}
