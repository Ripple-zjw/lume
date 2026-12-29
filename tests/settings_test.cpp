#include <windows.h>

#include <string>

#include "app/settings.h"
#include "core/log.h"
#include "test_framework.h"

namespace {

// 与 usage_test 同一套做法：把 APPDATA 指到工作区内的临时目录，析构时恢复，
// 保证 Save/Load 往返不会碰用户真实的 %APPDATA%\Lume\settings.conf。
class AppDataFixture {
 public:
  explicit AppDataFixture(const wchar_t* subdir) {
    wchar_t old[MAX_PATH * 2] = {};
    const DWORD length = GetEnvironmentVariableW(L"APPDATA", old, ARRAYSIZE(old));
    if (length > 0 && length < ARRAYSIZE(old)) old_ = old;
    wchar_t buffer[MAX_PATH] = {};
    GetFullPathNameW(subdir, ARRAYSIZE(buffer), buffer, nullptr);
    dir_ = buffer;
    SetEnvironmentVariableW(L"APPDATA", dir_.c_str());
    EnsureDirectory(dir_ + L"\\Lume");
  }
  ~AppDataFixture() {
    SetEnvironmentVariableW(L"APPDATA", old_.empty() ? nullptr : old_.c_str());
  }

 private:
  std::wstring dir_;
  std::wstring old_;
};

}  // namespace

TEST(SettingsDefaultsAreStable) {
  const AppSettings settings;
  CHECK_EQ(settings.theme, std::wstring(L"system"));
  CHECK_EQ(settings.hotkey, std::wstring(L"Alt+Space"));
  CHECK_FALSE(settings.autostart);
  CHECK_TRUE(settings.tray);
  CHECK_TRUE(settings.showAnim);
  CHECK_EQ(settings.indexSizeMB, 512);
  CHECK_EQ(settings.fileSearch, std::wstring(L"local"));
  CHECK_EQ(settings.logLevel, std::wstring(L"info"));
  CHECK_EQ(settings.indexDir.size(), static_cast<size_t>(0));
  CHECK_EQ(settings.fileRoots.size(), static_cast<size_t>(0));
}

TEST(SettingsShowAnimRoundTrips) {
  AppDataFixture fixture(L"build\\settings-test-showanim");
  AppSettings saved;
  saved.showAnim = false;
  CHECK_TRUE(SettingsStore::Save(saved));

  AppSettings loaded;
  CHECK_TRUE(SettingsStore::Load(&loaded));
  CHECK_FALSE(loaded.showAnim);

  saved.showAnim = true;
  CHECK_TRUE(SettingsStore::Save(saved));
  AppSettings reloaded;
  CHECK_TRUE(SettingsStore::Load(&reloaded));
  CHECK_TRUE(reloaded.showAnim);
}

TEST(SettingsCarriesDefaultFilterSet) {
  const AppSettings settings;
  CHECK_EQ(settings.filters.groups.size(), static_cast<size_t>(6));
  CHECK_EQ(settings.filters.active, 0);
  CHECK_TRUE(settings.filters.enabled);
  const std::vector<std::wstring> labels = FilterChipLabels(settings.filters);
  CHECK_EQ(labels.size(), static_cast<size_t>(7));
}

TEST(EmptyFilterCollectionAndRepeatedLoad) {
  AppDataFixture fixture(L"build\\settings-empty-filters");
  AppSettings source;
  source.filters.groups.clear();
  source.fileRoots = {L"C:\\Lume", L"D:\\文档"};
  CHECK_TRUE(SettingsStore::Save(source));
  AppSettings loaded;
  CHECK_TRUE(SettingsStore::Load(&loaded));
  CHECK_TRUE(SettingsStore::Load(&loaded));
  CHECK_TRUE(loaded.filters.groups.empty());
  CHECK_EQ(loaded.fileRoots, source.fileRoots);
}
