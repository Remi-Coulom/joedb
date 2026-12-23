#include "joedb/journal/Brotli_Decoder.h"
#include "joedb/error/Exception.h"
#include "joedb/error/assert.h"

#include <brotli/decode.h>

namespace joedb
{
 ////////////////////////////////////////////////////////////////////////////
 void Brotli_Decoder::decode
 ////////////////////////////////////////////////////////////////////////////
  (
   const std::string_view encoded,
   char *decoded,
   size_t decoded_size
  )
 {
  size_t brotli_decoded_size = decoded_size;

  const auto result = BrotliDecoderDecompress(
   encoded.size(),
   (const uint8_t *)(encoded.data()),
   &brotli_decoded_size,
   (uint8_t *)decoded
  );

  if (result != BROTLI_DECODER_RESULT_SUCCESS)
   throw Exception("Brotli decompression failed");

  JOEDB_RELEASE_ASSERT(brotli_decoded_size == decoded_size);
 }
}
