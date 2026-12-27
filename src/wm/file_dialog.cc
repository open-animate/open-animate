#include "wm/file_dialog.hh"

#include <SDL3/SDL.h>
#include <imgui.h>

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <memory>
#include <sstream>
#include <mutex>
#include <utility>
#include <vector>

namespace oanim {

namespace {

struct Request {
  FileDialogDone done;
  /* SDL needs the filter to stay alive until the dialog closes. */
  std::string filter_name;
  std::string pattern;
  SDL_DialogFileFilter filter{};
  /* A save's answer gets its extension and may ask before writing over a file (file_dialog_save_chosen). */
  bool save = false;
  std::string keep;
};

std::mutex g_mutex;
/* Finished dialogs: SDL may call back on another thread, so results wait here. */
std::vector<std::pair<Request *, std::string>> g_finished;

/* A save waiting on Replace or Cancel. */
struct Overwrite {
  std::string path;
  FileDialogDone done;
};
Overwrite g_overwrite;

/* The folder saved in last, this session, and the document open. */
std::string g_last_folder, g_document;

std::filesystem::path path_of(const std::string &utf8)
{
  return std::filesystem::path(std::u8string(utf8.begin(), utf8.end()));
}

std::string utf8_of(const std::filesystem::path &p)
{
  const std::u8string s = p.u8string();
  return std::string(s.begin(), s.end());
}

void SDLCALL dialog_callback(void *userdata, const char *const *filelist, int /*filter*/)
{
  std::string path;
  if (filelist && filelist[0]) {
    path = filelist[0];
  }
  std::lock_guard lock(g_mutex);
  g_finished.emplace_back(static_cast<Request *>(userdata), std::move(path));
}

Request *request_new(const char *filter_name, const char *pattern, FileDialogDone done)
{
  Request *request = new Request{std::move(done), filter_name, pattern};
  request->filter = {request->filter_name.c_str(), request->pattern.c_str()};
  return request;
}

/* What a dialog that writes somewhere is told to start at. */
std::string start_at(const std::string &name)
{
#ifdef __APPLE__
  return file_dialog_start(name, g_document, g_last_folder);
#else
  return name;
#endif
}

}  // namespace

std::string file_dialog_start(const std::string &name, const std::string &document, const std::string &last)
{
  const std::filesystem::path named = path_of(name);
  if (named.is_absolute()) {
    return name;
  }
  std::error_code ec;
  std::filesystem::path folder = path_of(last);
  if (last.empty() || !std::filesystem::is_directory(folder, ec)) {
    folder = path_of(document).parent_path();
  }
  if (!folder.is_absolute() || !std::filesystem::is_directory(folder, ec)) {
    const char *documents = SDL_GetUserFolder(SDL_FOLDER_DOCUMENTS);
    if (!documents) {
      documents = SDL_GetUserFolder(SDL_FOLDER_HOME);
    }
    if (!documents) {
      return name;
    }
    folder = path_of(documents);
  }
  /* (Joined to nothing, a folder ends in its slash.) */
  return utf8_of(folder / named.filename());
}

void file_dialog_open(const char *filter_name, const char *pattern, FileDialogDone done, const std::string &folder)
{
  Request *request = request_new(filter_name, pattern, std::move(done));
  SDL_ShowOpenFileDialog(dialog_callback, request, SDL_GL_GetCurrentWindow(), &request->filter, 1,
                         folder.empty() ? nullptr : folder.c_str(), false);
}

void file_dialog_save(const char *filter_name, const char *pattern, const std::string &default_path,
                      FileDialogDone done, const char *keep)
{
  Request *request = request_new(filter_name, pattern, std::move(done));
  request->save = true;
  request->keep = keep ? keep : "";
  const std::string start = start_at(default_path);
  SDL_ShowSaveFileDialog(dialog_callback, request, SDL_GL_GetCurrentWindow(), &request->filter, 1,
                         start.empty() ? nullptr : start.c_str());
}

void file_dialog_folder(FileDialogDone done)
{
  Request *request = request_new("", "", std::move(done));
  const std::string start = start_at("");
  SDL_ShowOpenFolderDialog(dialog_callback, request, SDL_GL_GetCurrentWindow(), start.empty() ? nullptr : start.c_str(),
                           false);
}

void file_dialog_process(const std::string &document)
{
  g_document = document;
  std::vector<std::pair<Request *, std::string>> finished;
  {
    std::lock_guard lock(g_mutex);
    finished.swap(g_finished);
  }
  for (auto &[request, path] : finished) {
    std::unique_ptr<Request> owned(request);
    if (const std::filesystem::path in = path_of(path).parent_path(); owned->save && in != in.root_path()) {
      g_last_folder = utf8_of(in);
    }
    if (!path.empty() && owned->done) {
      if (owned->save) {
        file_dialog_save_chosen(path, owned->pattern.c_str(), std::move(owned->done), owned->keep.c_str());
      }
      else {
        owned->done(path);
      }
    }
  }
}

bool file_dialog_save_target(const std::string &path, const char *pattern, std::string *r_path, const char *keep)
{
  std::string ext = utf8_of(path_of(path).extension());
  std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return char(std::tolower(c)); });
  std::vector<std::string> exts;
  std::stringstream list(std::string(pattern ? pattern : "") + ";" + (keep ? keep : ""));
  for (std::string e; std::getline(list, e, ';');) {
    if (!e.empty() && e != "*") {
      std::transform(e.begin(), e.end(), e.begin(), [](unsigned char c) { return char(std::tolower(c)); });
      exts.push_back("." + e);
    }
  }
  const bool has = exts.empty() || std::find(exts.begin(), exts.end(), ext) != exts.end();
  *r_path = has ? path : path + exts.front();
  std::error_code ec;
  return !has && std::filesystem::exists(path_of(*r_path), ec);
}

void file_dialog_save_chosen(const std::string &path, const char *pattern, FileDialogDone done, const char *keep)
{
  std::string target;
  if (file_dialog_save_target(path, pattern, &target, keep)) {
    g_overwrite = {target, std::move(done)};
    return;
  }
  if (done) {
    done(target);
  }
}

std::string file_dialog_overwrite_pending()
{
  return g_overwrite.path;
}

void file_dialog_overwrite_answer(bool replace)
{
  Overwrite asked = std::move(g_overwrite);
  g_overwrite = {};
  if (replace && asked.done) {
    asked.done(asked.path);
  }
}

void file_dialog_overwrite_draw()
{
  const char *popup = "Replace File?";
  if (g_overwrite.path.empty()) {
    return;
  }
  if (!ImGui::IsPopupOpen(popup)) {
    ImGui::OpenPopup(popup);
  }
  if (!ImGui::BeginPopupModal(popup, nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
    return;
  }
  const std::filesystem::path p = path_of(g_overwrite.path);
  ImGui::Text("\"%s\" already exists in", utf8_of(p.filename()).c_str());
  ImGui::TextDisabled("%s", utf8_of(p.parent_path()).c_str());
  ImGui::TextUnformatted("Replace it? Its contents will be lost.");
  ImGui::Spacing();
  int answer = 0;
  if (ImGui::Button("Replace")) {
    answer = 1;
  }
  ImGui::SameLine();
  if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
    answer = -1;
  }
  if (answer != 0) {
    ImGui::CloseCurrentPopup();
  }
  ImGui::EndPopup();
  if (answer != 0) {
    file_dialog_overwrite_answer(answer > 0);
  }
}

}  // namespace oanim
