#include "commands.h"

namespace esphome::commands {

JsonDocument YamlCommandBase::parse_(const char *args, size_t length, const char **problem) const {
  JsonDocument document;
  if (args != nullptr && length != 0)
    document = json::parse_json(reinterpret_cast<const uint8_t *>(args), length);
  const JsonObjectConst root = document.as<JsonObjectConst>();
  for (uint8_t i = 0; i < this->count_; i++) {
    if (root[this->strings_[1 + i]].isNull()) {
      *problem = "missing argument";
      break;
    }
  }
  return document;
}

template<> bool command_arg<bool>(JsonVariantConst value) { return value.as<bool>(); }

template<> int32_t command_arg<int32_t>(JsonVariantConst value) { return value.as<int32_t>(); }

template<> float command_arg<float>(JsonVariantConst value) { return value.as<float>(); }

template<> std::string command_arg<std::string>(JsonVariantConst value) {
  const char *text = value.as<const char *>();
  return text != nullptr ? std::string(text) : std::string();
}

template<> std::vector<bool> command_arg<std::vector<bool>>(JsonVariantConst value) {
  const JsonArrayConst items = value.as<JsonArrayConst>();
  std::vector<bool> result;
  result.reserve(items.size());
  for (const JsonVariantConst item : items)
    result.push_back(item.as<bool>());
  return result;
}

template<> std::vector<int32_t> command_arg<std::vector<int32_t>>(JsonVariantConst value) {
  const JsonArrayConst items = value.as<JsonArrayConst>();
  std::vector<int32_t> result;
  result.reserve(items.size());
  for (const JsonVariantConst item : items)
    result.push_back(item.as<int32_t>());
  return result;
}

template<> std::vector<float> command_arg<std::vector<float>>(JsonVariantConst value) {
  const JsonArrayConst items = value.as<JsonArrayConst>();
  std::vector<float> result;
  result.reserve(items.size());
  for (const JsonVariantConst item : items)
    result.push_back(item.as<float>());
  return result;
}

template<> std::vector<std::string> command_arg<std::vector<std::string>>(JsonVariantConst value) {
  const JsonArrayConst items = value.as<JsonArrayConst>();
  std::vector<std::string> result;
  result.reserve(items.size());
  for (const JsonVariantConst item : items)
    result.push_back(command_arg<std::string>(item));
  return result;
}

}
