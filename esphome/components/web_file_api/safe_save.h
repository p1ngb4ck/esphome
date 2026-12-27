#pragma once

#include "esphome/core/defines.h"

#if defined(USE_WEBSERVER_FILE_API) && defined(USE_ESP_IDF)

#include "esphome/components/storage/storage.h"
#include "esphome/components/storage/storage_worker.h"

namespace esphome::web_file_api {

// Before a stored pointer goes to the worker: the storage may be deleted
inline bool storage_present(const storage::Storage *s) {
  return storage::global_storage_registry != nullptr && storage::global_storage_registry->is_registered(s);
}

// Writes a file beside its target and puts it in place at the end. Main loop.
class SafeSave {
 public:
  // Nothing held
  static constexpr uint8_t NONE = 0xFE;
  // The storage cannot rename in place: the target itself is written
  static constexpr uint8_t DIRECT = 0xFF;

  // path: where to write; id: for commit() or discard(), which free it
  storage::StorageError begin(storage::PathStorage *ps, const char *target, char *path, size_t size, uint8_t *id);
  // target stays valid until done, which always comes
  void commit(uint8_t id, const char *target, bool overwrite, storage::CompletionCallback done);
  // With DIRECT it removes the target
  void discard(uint8_t id, storage::PathStorage *ps, const char *target, storage::CompletionCallback done);

 protected:
  enum class Step : uint8_t { WRITING, WAITING, PLACE, LOOK, ASIDE, SWAP, RESTORE, DROP, CLEAN };

  struct Save {
    storage::PathStorage *storage{nullptr};
    const char *target{nullptr};
    storage::FileStat *stat{nullptr};
    storage::CompletionCallback done;
    storage::StorageError result{storage::StorageError::STORAGE_ERROR_OK};
    Step step{Step::WRITING};
    bool overwrite{false};
    bool aside{false};
  };

  static bool name_(char *out, size_t size, const char *target, const char *kind, uint8_t id);
  void next_(const storage::PathStorage *ps);
  void run_(uint8_t id, Step step);
  void step_done_(uint8_t id, storage::StorageError err);
  void finish_(uint8_t id);

  // An upload, its flush, and a PUT each over HTTP and HTTPS
  Save saves_[4];
};

}

#endif
