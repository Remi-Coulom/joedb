#include "./Test_File.h"
#include "joedb/journal/Readonly_Memory_File.h"
#include "joedb/journal/Async_Reader.h"
#include "joedb/journal/Async_Writer.h"
#include "joedb/journal/Stream_File.h"
#include "joedb/journal/File_Buffer.h"

#include "gtest/gtest.h"

#include <sstream>

namespace joedb
{
 TEST(File_Buffer, compact_integer_boundaries)
 {
  const uint64_t values[] =
  {
   0, 1, 31, 32, 8191, 8192, (uint64_t(1) << 21) - 1, uint64_t(1) << 21,
   (uint64_t(1) << 29) - 1, uint64_t(1) << 29, (uint64_t(1) << 37) - 1,
   uint64_t(1) << 37, (uint64_t(1) << 45) - 1, uint64_t(1) << 45,
   (uint64_t(1) << 53) - 1, uint64_t(1) << 53, (uint64_t(1) << 61) - 1
  };
  for (const size_t prefix: {size_t(0), size_t(4089), size_t(4095), size_t(4096)})
  {
   SCOPED_TRACE(prefix);
   Memory_File file;
   File_Buffer buffer(file);
   const std::string padding(prefix, 'p');
   buffer.write_data(padding.data(), padding.size());
   buffer.compact_write<uint64_t>((uint64_t(1) << 61) - 1);
   for (const auto value: values)
    buffer.compact_write(value);
   const auto end = buffer.get_position();
   buffer.set_position(0);
   std::string read_padding(prefix, '?');
   buffer.read_data(read_padding.data(), read_padding.size());
   EXPECT_EQ(read_padding, padding);
   EXPECT_EQ(buffer.compact_read<uint64_t>(), (uint64_t(1) << 61) - 1);
   for (const auto value: values)
   {
    SCOPED_TRACE(value);
    EXPECT_EQ(buffer.compact_read<uint64_t>(), value);
   }
   EXPECT_EQ(buffer.get_position(), end);
  }
 }

 ////////////////////////////////////////////////////////////////////////////
 TEST(File_Buffer, copy)
 ////////////////////////////////////////////////////////////////////////////
 {
  const uint64_t magic = 1234567;

  Test_File file;
  File_Buffer file_buffer(file);
  file_buffer.write<uint64_t>(magic);
  file_buffer.flush();

  Test_File copy;
  file.copy_to(copy, 0, sizeof(uint64_t));
  File_Buffer copy_buffer(copy);

  EXPECT_EQ(copy_buffer.read<uint64_t>(), magic);

  EXPECT_TRUE(file.equal_to(copy, 0, 8));

  Test_File not_copy;

  EXPECT_FALSE(file.equal_to(not_copy, 0, 8));

  copy_buffer.flush();
  copy_buffer.write<uint64_t>(magic + 1);

  EXPECT_FALSE(file.equal_to(not_copy, 0, 8));
 }

 ////////////////////////////////////////////////////////////////////////////
 TEST(File_Buffer, copy_to_bug)
 ////////////////////////////////////////////////////////////////////////////
 {
  class Unknown_Size_File: public Memory_File
  {
   public:
    int64_t get_size() const override
    {
     return -1;
    }
  };

  constexpr uint64_t magic = 1234567;
  constexpr int N = 1000000;

  Unknown_Size_File file;
  File_Buffer file_buffer(file);
  for (int i = N; --i >= 0;)
   file_buffer.write<uint64_t>(magic);
  file_buffer.flush();

  Unknown_Size_File copy;
  file.copy_to(copy);
  File_Buffer copy_buffer(file);

  EXPECT_EQ(copy_buffer.read<uint64_t>(), magic);
  EXPECT_TRUE(copy.equal_to(file, 0, N * sizeof(uint64_t)));
 }

 ////////////////////////////////////////////////////////////////////////////
 TEST(File_Buffer, large_copy)
 ////////////////////////////////////////////////////////////////////////////
 {
  const uint64_t magic = 1234567;
  const size_t count = 100000;

  Memory_File file;
  {
   File_Buffer file_buffer(file);
   for (size_t i = 0; i < 1 + 2 * count; i++)
    file_buffer.write<uint64_t>(magic);
   file_buffer.flush();
  }

  Memory_File copy;
  {
   File_Buffer file_buffer(copy);
   file_buffer.write<uint64_t>(~magic);
   file_buffer.flush();
  }

  file.copy_to(copy, sizeof(uint64_t), sizeof(uint64_t) * count);
  File_Buffer file_buffer(copy);
  EXPECT_EQ(file_buffer.read<uint64_t>(), ~magic);

  for (size_t i = 0; i < count; i++)
   EXPECT_EQ(file_buffer.read<uint64_t>(), magic);
 }

 ////////////////////////////////////////////////////////////////////////////
 TEST(File_Buffer, readonly_memory_file)
 ////////////////////////////////////////////////////////////////////////////
 {
  const char data[] = {0, 1, 2, 3};
  const size_t size = sizeof(data);

  Readonly_Memory_File file(data, size);
  File_Buffer file_buffer(file);

  EXPECT_EQ(file_buffer.read<uint32_t>(), 0x03020100UL);
  EXPECT_EQ(4, file_buffer.get_position());
  EXPECT_ANY_THROW(file_buffer.read<uint32_t>());
  EXPECT_EQ(4, file_buffer.get_position());
  EXPECT_ANY_THROW(file_buffer.read<uint32_t>());
  EXPECT_EQ(4, file_buffer.get_position());

  file_buffer.set_position(0);
  EXPECT_EQ(0, file_buffer.get_position());
  EXPECT_EQ(0, file_buffer.read<uint8_t>());
  EXPECT_EQ(1, file_buffer.read<uint8_t>());
  EXPECT_EQ(2, file_buffer.read<uint8_t>());
  EXPECT_EQ(3, file_buffer.read<uint8_t>());
 }

 ////////////////////////////////////////////////////////////////////////////
 static void check_data(int32_t *data, int32_t start, int32_t count)
 ////////////////////////////////////////////////////////////////////////////
 {
  for (int i = 0; i < count; i++)
  {
   ASSERT_EQ(start + i, data[i]);
  }
 }

 ////////////////////////////////////////////////////////////////////////////
 TEST(File_Buffer, write_data_boundaries)
 ////////////////////////////////////////////////////////////////////////////
 {
  for (const size_t prefix: {size_t(0), size_t(4095)})
  {
   for (const size_t size: {size_t(0), size_t(8), size_t(9), size_t(4096), size_t(4104)})
   {
    Memory_File file;
    File_Buffer buffer(file);
    const std::string first(prefix, 'a');
    const std::string second(size, 'b');
    buffer.write_data(first.data(), first.size());
    buffer.write_data(second.data(), second.size());
    EXPECT_EQ(buffer.get_position(), int64_t(prefix + size));
    buffer.flush();
    EXPECT_EQ(file.get_data(), first + second);
   }
  }
 }

 ////////////////////////////////////////////////////////////////////////////
 TEST(File_Buffer, read_data)
 ////////////////////////////////////////////////////////////////////////////
 {
  const size_t buffer_size = (1 << 10);
  const int32_t file_size = int32_t(buffer_size) * 10;

  Test_File file;
  File_Buffer file_buffer(file);
  for (int32_t i = 0; i < file_size; i++)
   file_buffer.write<int32_t>(i);

  std::vector<int32_t> data(file_size);

  file_buffer.set_position(0);
  file_buffer.read_data((char *)data.data(), sizeof(int32_t) * file_size);
  check_data(data.data(), 0, file_size);
  EXPECT_ANY_THROW(file_buffer.read<int32_t>());

  file_buffer.set_position(4);
  file_buffer.read_data((char *)data.data(), sizeof(int32_t) * buffer_size / 2);
  check_data(data.data(), 1, buffer_size / 2);

  file_buffer.read_data((char *)data.data(), sizeof(int32_t) * buffer_size);
  check_data(data.data(), 1 + buffer_size / 2, buffer_size);

  EXPECT_ANY_THROW
  (
   file_buffer.read_data((char *)data.data(), sizeof(int32_t) * file_size)
  );
 }

 ////////////////////////////////////////////////////////////////////////////
 TEST(File_Buffer, async)
 ////////////////////////////////////////////////////////////////////////////
 {
 #if 1
  Test_File file;
 #else
  File file("file.joedb", Open_Mode::create_new);
 #endif

  File_Buffer file_buffer(file);
  for (int32_t i = 0; i < 10000; i++)
   file_buffer.write<int32_t>(i);
  file_buffer.flush();

  Async_Reader reader1(file, 0, 128);
  Async_Reader reader2(file, 128, 256);
  Async_Writer writer(file, 40000);

 #if 1
  Test_File file1;
  Test_File file2;
 #else
  File file1("file1.joedb", Open_Mode::create_new);
  File file2("file2.joedb", Open_Mode::create_new);
 #endif

  Async_Writer writer1(file1, 0);
  Async_Writer writer2(file2, 0);

  const size_t buffer_size = 32;
  char buffer[buffer_size];

  for (int32_t i = 4; --i >= 0;)
  {
   {
    const size_t n1 = reader1.read(buffer, buffer_size);
    EXPECT_EQ(n1, buffer_size);
    writer1.write(buffer, n1);
   }

   {
    const size_t n2 = reader2.read(buffer, buffer_size);
    EXPECT_EQ(n2, buffer_size);
    writer2.write(buffer, n2);
   }

   writer.write((char *)&i, sizeof(int32_t));
  }

  file_buffer.set_position(0);
  File_Buffer file1_buffer(file1);
  File_Buffer file2_buffer(file2);

  for (int i = 0; i < 32; i++)
  {
   ASSERT_EQ(file_buffer.read<int32_t>(), i);
   ASSERT_EQ(file1_buffer.read<int32_t>(), i);
   ASSERT_EQ(file2_buffer.read<int32_t>(), i + 32);
  }

  file_buffer.set_position(40000);
  for (int32_t i = 4; --i >= 0;)
   EXPECT_EQ(file_buffer.read<int32_t>(), i);
 }

 ////////////////////////////////////////////////////////////////////////////
 TEST(File_Buffer, async_large_range)
 {
  Readonly_Memory_File file("abc");
  Async_Reader reader(file, 0, int64_t(1) << 32);
  char byte = 0;
  EXPECT_EQ(reader.read(&byte, 1), 1);
  EXPECT_EQ(byte, 'a');
 }

 TEST(File_Buffer, async_more_capacity)
 ////////////////////////////////////////////////////////////////////////////
 {
  Test_File file;
  {
   File_Buffer file_buffer(file);
   for (int32_t i = 0; i < 10000; i++)
    file_buffer.write<int32_t>(i);
   file_buffer.flush();
  }

  Async_Reader reader(file, 4, 8);
  const size_t buffer_size = 16;
  char buffer[buffer_size];

  EXPECT_EQ(4UL, reader.read(buffer, buffer_size));
 }

 ////////////////////////////////////////////////////////////////////////////
 TEST(File_Buffer, flush_and_position)
 ////////////////////////////////////////////////////////////////////////////
 {
  Memory_File file;
  File_Buffer file_buffer(file);
  file_buffer.write<int>(1234);
  file_buffer.write<int>(5678);
  file_buffer.flush();
  file_buffer.set_position(0);
  EXPECT_EQ(0, file_buffer.get_position());
  EXPECT_EQ(1234, file_buffer.read<int>());
  EXPECT_EQ(file_buffer.get_position(), 4);
  file_buffer.flush();
  EXPECT_EQ(file_buffer.get_position(), 4);
 }

 ////////////////////////////////////////////////////////////////////////////
 TEST(File_Buffer, compact_read_bug)
 ////////////////////////////////////////////////////////////////////////////
 {
  Memory_File file;
  File_Buffer file_buffer(file);
  file_buffer.write<uint8_t>(0x12);
  file_buffer.write<uint8_t>(0xc0);
  file_buffer.write<uint8_t>(0x00);
  file_buffer.set_position(0);

  EXPECT_EQ(file_buffer.read<uint8_t>(), 0x12);
  EXPECT_ANY_THROW(file_buffer.compact_read<int8_t>());
 }

 ////////////////////////////////////////////////////////////////////////////
 TEST(File_Buffer, position)
 ////////////////////////////////////////////////////////////////////////////
 {
  std::stringbuf sb;
  Stream_File file(sb, Open_Mode::write_existing);
  File_Buffer file_buffer(file);

  file_buffer.write<char>(0);
  file_buffer.write<char>(1);
  file_buffer.write<char>(2);
  file_buffer.write<char>(3);

  file_buffer.set_position(0);

  Async_Reader reader(file, 1, 3);
  char buffer[2];
  reader.read(buffer, 2);
  EXPECT_EQ(buffer[0], 1);
  EXPECT_EQ(buffer[1], 2);
  EXPECT_EQ(file_buffer.read<char>(), 0);
 }

 ////////////////////////////////////////////////////////////////////////////
 TEST(File_Buffer, get_position)
 ////////////////////////////////////////////////////////////////////////////
 {
  Memory_File file;
  File_Buffer file_buffer(file);

  EXPECT_EQ(file_buffer.get_position(), 0);
  file_buffer.write<char>(0);
  EXPECT_EQ(file_buffer.get_position(), 1);
  file_buffer.write<char>(1);
  EXPECT_EQ(file_buffer.get_position(), 2);

  file_buffer.set_position(0);
  EXPECT_EQ(file_buffer.get_position(), 0);
  file_buffer.read<char>();
  EXPECT_EQ(file_buffer.get_position(), 1);
  file_buffer.read<char>();
  EXPECT_EQ(file_buffer.get_position(), 2);
 }

 ////////////////////////////////////////////////////////////////////////////
 TEST(File_Buffer, blob_io)
 ////////////////////////////////////////////////////////////////////////////
 {
  Memory_File file;
  File_Buffer file_buffer(file);
  file_buffer.write_blob(Blob(123, 456));
  file_buffer.set_position(0);
  const Blob blob = file_buffer.read_blob();
  EXPECT_EQ(blob.get_position(), 123);
  EXPECT_EQ(blob.get_size(), 456);
 }
}
