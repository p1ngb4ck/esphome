#include "safe_save.h"

#if defined(USE_WEBSERVER_FILE_API) && defined(USE_ESP_IDF)

#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

#include <algorithm>
#include <cstdio>
#include <iterator>
#include <new>
#include <utility>

namespace esphome::web_file_api {

using storage::StorageError;

static const char *const TAG = "web_file_api.save";

static const char *const TEMP = "uploading";
static const char *const OLD = "replaced";

bool SafeSave::name_(char *out, size_t size, const char *target, const char *kind, uint8_t id) {
  const int n = snprintf(out, size, "%s.%s-%u", target, kind, static_cast<unsigned>(id + 1));
  return n > 0 && static_cast<size_t>(n) < size;
}

StorageError SafeSave::begin(storage::PathStorage *ps, const char *target, char *path, size_t size, uint8_t *id) {
  if (target[0] == '\0' || (target[0] == '/' && target[1] == '\0'))
    return StorageError::STORAGE_ERROR_INVALID_ARGS;
  size = std::min<size_t>(size, storage::STORAGE_PATH_MAX);
  if ((ps->get_capabilities() & storage::StorageCaps::STORAGE_CAP_RENAME) == 0) {
    const int n = snprintf(path, size, "%s", target);
    if (n < 0 || static_cast<size_t>(n) >= size)
      return StorageError::STORAGE_ERROR_INVALID_ARGS;
    *id = DIRECT;
    return StorageError::STORAGE_ERROR_OK;
  }
  for (uint8_t i = 0; i < std::size(this->saves_); i++) {
    if (this->saves_[i].storage != nullptr)
      continue;
    // Both kinds have the same length, so the old file's name fits too
    if (!name_(path, size, target, TEMP, i))
      return StorageError::STORAGE_ERROR_INVALID_ARGS;
    this->saves_[i].storage = ps;
    *id = i;
    return StorageError::STORAGE_ERROR_OK;
  }
  return StorageError::STORAGE_ERROR_NOT_READY;
}

void SafeSave::commit(uint8_t id, const char *target, bool overwrite, storage::CompletionCallback done) {
  if (id == DIRECT) {
    done(StorageError::STORAGE_ERROR_OK);
    return;
  }
  Save &save = this->saves_[id];
  save.target = target;
  save.overwrite = overwrite;
  save.done = std::move(done);
  save.step = Step::WAITING;
  this->next_(save.storage);
}

void SafeSave::discard(uint8_t id, storage::PathStorage *ps, const char *target, storage::CompletionCallback done) {
  if (id == DIRECT) {
    StorageError err = StorageError::STORAGE_ERROR_NOT_READY;
    if (storage_present(ps))
      err = storage::global_storage_worker->async_remove(ps, target, storage::CompletionCallback(done), nullptr, false);
    if (err != StorageError::STORAGE_ERROR_OK)
      done(err);
    return;
  }
  Save &save = this->saves_[id];
  save.target = target;
  save.done = std::move(done);
  this->run_(id, Step::CLEAN);
}

// One file at a time is put in place on a storage
void SafeSave::next_(const storage::PathStorage *ps) {
  for (const Save &save : this->saves_) {
    if (save.storage == ps && save.step > Step::WAITING)
      return;
  }
  for (uint8_t i = 0; i < std::size(this->saves_); i++) {
    if (this->saves_[i].storage == ps && this->saves_[i].step == Step::WAITING) {
      this->run_(i, Step::PLACE);
      return;
    }
  }
}

void SafeSave::run_(uint8_t id, Step step) {
  Save &save = this->saves_[id];
  save.step = step;
  const bool old = step == Step::ASIDE || step == Step::RESTORE || step == Step::DROP;
  char name[storage::STORAGE_PATH_MAX];
  name_(name, sizeof(name), save.target, old ? OLD : TEMP, id);
  const auto done = [this, id](StorageError err) { this->step_done_(id, err); };
  storage::PathStorage *ps = save.storage;
  storage::StorageWorker *worker = storage::global_storage_worker;
  StorageError err = StorageError::STORAGE_ERROR_NOT_READY;
  if (storage_present(ps)) {
    switch (step) {
      case Step::PLACE:
      case Step::SWAP:
      case Step::RESTORE:
        err = worker->async_move(ps, name, ps, save.target, done, nullptr, false);
        break;
      case Step::LOOK:
        save.stat = RAMAllocator<storage::FileStat>(RAMAllocator<storage::FileStat>::ALLOC_EXTERNAL).allocate(1);
        if (save.stat == nullptr) {
          err = StorageError::STORAGE_ERROR_NO_SPACE;
          break;
        }
        new (save.stat) storage::FileStat{};
        err = worker->async_stat(ps, save.target, save.stat, done);
        break;
      case Step::ASIDE:
        err = worker->async_move(ps, save.target, ps, name, done, nullptr, true);
        break;
      default:
        err = worker->async_remove(ps, name, done, nullptr, false);
        break;
    }
  }
  if (err != StorageError::STORAGE_ERROR_OK)
    this->step_done_(id, err);
}

void SafeSave::step_done_(uint8_t id, StorageError err) {
  Save &save = this->saves_[id];
  const bool ok = err == StorageError::STORAGE_ERROR_OK;
  switch (save.step) {
    case Step::PLACE:
      if (err == StorageError::STORAGE_ERROR_ALREADY_EXISTS && save.overwrite) {
        this->run_(id, Step::LOOK);
        return;
      }
      save.result = err;
      if (ok)
        break;
      this->run_(id, Step::CLEAN);
      return;
    case Step::LOOK: {
      const bool folder = ok && save.stat->is_dir;
      if (save.stat != nullptr)
        RAMAllocator<storage::FileStat>(RAMAllocator<storage::FileStat>::ALLOC_EXTERNAL).deallocate(save.stat, 1);
      save.stat = nullptr;
      if (ok && !folder) {
        this->run_(id, Step::ASIDE);
      } else if (err == StorageError::STORAGE_ERROR_NOT_FOUND) {
        this->run_(id, Step::SWAP);
      } else {
        save.result = folder ? StorageError::STORAGE_ERROR_INVALID_ARGS : err;
        this->run_(id, Step::CLEAN);
      }
      return;
    }
    case Step::ASIDE:
      save.aside = ok;
      save.result = err;
      this->run_(id, ok ? Step::SWAP : Step::RESTORE);
      return;
    case Step::SWAP:
      save.result = err;
      this->run_(id, ok ? Step::DROP : Step::RESTORE);
      return;
    case Step::RESTORE:
      // A file is under the target's name: the old one is not needed
      if (err == StorageError::STORAGE_ERROR_ALREADY_EXISTS) {
        this->run_(id, Step::DROP);
        return;
      }
      if (!ok && (save.aside || err != StorageError::STORAGE_ERROR_NOT_FOUND)) {
        ESP_LOGE(TAG, "'%s' not put back (%s): old and new are kept as '.%s-%u' and '.%s-%u'", save.target,
                 storage::error_to_string(err), OLD, static_cast<unsigned>(id + 1), TEMP,
                 static_cast<unsigned>(id + 1));
        break;
      }
      this->run_(id, Step::CLEAN);
      return;
    case Step::DROP:
      if (save.result == StorageError::STORAGE_ERROR_OK)
        break;
      this->run_(id, Step::CLEAN);
      return;
    default:
      break;
  }
  this->finish_(id);
}

void SafeSave::finish_(uint8_t id) {
  Save &save = this->saves_[id];
  const storage::PathStorage *ps = save.storage;
  const StorageError result = save.result;
  storage::CompletionCallback done = std::move(save.done);
  save = Save{};
  this->next_(ps);
  done(result);
}

}

#endif
