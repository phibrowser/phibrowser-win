#include "client/phi_data_core_browser_session.h"
#include <windows.h>
#include <cassert>
#include <cstdio>
using namespace phi_client::data_core;
int main(){
 const std::wstring path=L"C:\\phi-cu-browser-factory-gate-20261225-never-created";
 assert(GetFileAttributesW(path.c_str())==INVALID_FILE_ATTRIBUTES && GetLastError()==ERROR_FILE_NOT_FOUND);
 BrowserHost::Upgrade upgrade;upgrade.user_data=path;upgrade.backup=path+L"-backup";upgrade.request.account_storage_id="synthetic";upgrade.generation=7;upgrade.validation=kWindowsUpgradeValidation;
 int quiesced=0;upgrade.quiesce=[&]{++quiesced;return true;};
 // No API is supplied: a closed build gate must reject before touching it.
 auto make=[&]{return BrowserRuntimeFactory({},nullptr,nullptr,{},upgrade);};
 assert(!make()("other",7,{}));assert(!make()("synthetic",8,{}));
 auto once=make();auto copied=once;auto unused=once("synthetic",7,{});assert(unused);assert(!once("synthetic",7,{}));assert(!copied("synthetic",7,{}));unused->Stop();unused.reset();
 UiSession ui;std::vector<std::function<void()>> ui_tasks,retire_tasks;
 SessionBinding binding(ui,[&](auto f){ui_tasks.push_back(std::move(f));},[&](auto f){retire_tasks.push_back(std::move(f));});
 assert(!binding.Start("synthetic",7,make()));assert(binding.retiring());assert(retire_tasks.size()==1);assert(ui.store().route()==BrowserStore::Route::kUnavailable);
 assert(!quiesced && ui_tasks.empty());retire_tasks.front()();retire_tasks.clear();assert(!binding.retiring());
 assert(GetFileAttributesW(path.c_str())==INVALID_FILE_ATTRIBUTES && GetLastError()==ERROR_FILE_NOT_FOUND);
 assert(GetFileAttributesW((path+L"-backup").c_str())==INVALID_FILE_ATTRIBUTES && GetLastError()==ERROR_FILE_NOT_FOUND);
 std::puts("PASS concrete Windows startup factory: wrong account/generation refused; closed validation gates cause no runtime open, quiescence, files or backup; retirement joined");
}
