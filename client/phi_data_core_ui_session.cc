// Copyright 2026 Phinomenon Inc. Licensed under Apache-2.0.
#include "client/phi_data_core_ui_session.h"
#include "client/phi_data_core_trace.h"
#include <algorithm>
#include <cmath>
#include <set>
namespace phi_client::data_core {
UiSession::~UiSession(){alive_.reset();}
std::shared_ptr<const model::RulesView> UiSession::Rules() const {
  auto s=store_.snapshot();
  if(!Spaces() || !s || s->stale.Has(host::Family::kRules) || !s->rules || s->rules->dropped)return {};
  return s->rules;
}
std::shared_ptr<const model::SettingsView> UiSession::Settings() const {
  auto s=store_.snapshot();
  if(store_.route()!=BrowserStore::Route::kCore || !s || s->stale.Has(host::Family::kSettings))return {};
  return s->settings;
}
bool UiSession::EditSetting(std::string operation,host::EditSetting edit,CommandWork::Done done){
  if(!Settings() || !commands_ || !done)return false;
  using K=host::SettingKey;
  const auto* text=std::get_if<std::string>(&edit.value);
  const auto* integer=std::get_if<int64_t>(&edit.value);
  bool valid=false;
  switch(edit.key){
    case K::kOpenNewTabPageOnCmdT:case K::kAlwaysShowUrlPath:
    case K::kAlwaysShowBookmarkBar:case K::kShowBookmarkBarOnNewTabPage:
    case K::kSuppressCloseIncognitoSpaceWarning:case K::kSelectionTint:
    case K::kNewTabsAtTop: valid=std::holds_alternative<bool>(edit.value);break;
    case K::kLayoutMode:valid=text && (*text=="balanced" || *text=="comfortable" || *text=="performance");break;
    case K::kAutoPictureInPictureMode:valid=text && (*text=="off" || *text=="normal" || *text=="parked");break;
    case K::kTheme:valid=text && !text->empty() && text->size()<=16384 && text->find('\0')==std::string::npos;break;
    case K::kAppearance:valid=integer && *integer>=0 && *integer<=2;break;
    default:break; // Pin scope and default role require their own commands.
  }
  if(!valid)return false;
  host::Command command;command.kind=std::move(edit);
  return commands_->Submit(std::move(operation),std::move(command),std::move(done));
}
bool UiSession::EditRules(std::string operation,host::EditRules edits,CommandWork::Done done){
  auto view=Rules();if(!view || !commands_ || !done)return false;
  auto exists=[&](const std::string& id){for(const auto& r:view->rules)if(r.id==id)return true;return false;};
  for(const auto& e:edits.edits)if(!exists(e.id))return false;
  for(const auto& id:edits.deletes)if(!exists(id))return false;
  if(edits.edits.empty() && edits.creates.empty() && edits.deletes.empty())return false;
  host::Command command;command.kind=std::move(edits);
  return commands_->Submit(std::move(operation),std::move(command),std::move(done));
}
std::shared_ptr<const model::SpacesView> UiSession::Spaces() const {
  auto s=store_.snapshot();
  if(store_.route()!=BrowserStore::Route::kCore || !s ||
      s->stale.Has(host::Family::kSpaces) || s->stale.Has(host::Family::kProfiles))return {};
  return s->spaces;
}
namespace {
bool AvailableSpace(const std::shared_ptr<const model::SpacesView>& view,const std::string& id){
  if(view)for(const auto& row:view->spaces)if(row.id==id)return row.profile_available;
  return false;
}
bool Text(const std::string& value){return value.size()<=16384 && value.find('\0')==std::string::npos;}
}
bool UiSession::EditSpace(std::string operation,host::EditSpace edit,CommandWork::Done done){
  if(!AvailableSpace(Spaces(),edit.space) || !commands_ || !done ||
      (!edit.name && !edit.icon_name && !edit.color_hex) ||
      (edit.name && (edit.name->empty() || !Text(*edit.name))) ||
      (edit.icon_name && !Text(*edit.icon_name)) || (edit.color_hex && !Text(*edit.color_hex)))return false;
  host::Command command;command.kind=std::move(edit);
  return commands_->Submit(std::move(operation),std::move(command),std::move(done));
}
bool UiSession::RenameSpace(std::string operation,std::string space,std::string name,CommandWork::Done done){
  host::EditSpace edit;edit.space=std::move(space);edit.name=std::move(name);
  return EditSpace(std::move(operation),std::move(edit),std::move(done));
}
struct UiSession::SpaceSequence {
  std::string operation,account,store;
  uint64_t generation=0;
  SpaceResult result;
  std::vector<host::Command> steps;
  SpaceDone done;
  unsigned retries=0;
  int64_t refresh_revision=0;
  bool waiting=false;
  std::optional<model::SpaceView> expected_space;
};
bool UiSession::ApplySpacePlan(std::string operation,SpacePlan plan,SpaceDone done){
  auto s=store_.snapshot();
  if(!Spaces() || !s || !s->stale.empty() || !commands_ || !done || operation.size()!=16 ||
      (plan.create && plan.edit) || plan.presentation.size()>8)return false;
  auto seq=std::make_shared<SpaceSequence>();seq->operation=std::move(operation);
  seq->account=s->account;seq->store=s->store;seq->generation=s->generation;seq->done=std::move(done);
  auto append=[&](auto value){host::Command command;command.kind=std::move(value);seq->steps.push_back(std::move(command));};
  if(plan.create){
    const auto& c=*plan.create;bool available=false;
    for(const auto& p:s->profiles->profiles)if(p.id==c.profile)available=p.available && !p.device_only;
    if(!available || c.name.empty() || !Text(c.name) || !Text(c.icon_name) || !Text(c.color_hex) || !Text(c.root_title))return false;
    append(std::move(*plan.create));
  }else{
    if(plan.edit)seq->result.space=plan.edit->space;
    else if(plan.theme)seq->result.space=plan.theme->space;
    else if(!plan.presentation.empty())seq->result.space=plan.presentation.front().space;
    if(!AvailableSpace(s->spaces,seq->result.space))return false;
    if(plan.edit){const auto& e=*plan.edit;
      if((e.name && (e.name->empty() || !Text(*e.name))) || (e.icon_name && !Text(*e.icon_name)) || (e.color_hex && !Text(*e.color_hex)))return false;
      if(e.name || e.icon_name || e.color_hex)append(std::move(*plan.edit));
    }
  }
  if(plan.theme){auto& t=*plan.theme;
    if((!t.space.empty() && t.space!=seq->result.space) || (t.pinned && (t.pinned->theme.empty() || !Text(t.pinned->theme) || !Text(t.pinned->resolved_color_hex))))return false;
    append(std::move(t));
  }
  for(auto& p:plan.presentation){
    if((!p.space.empty() && p.space!=seq->result.space) || p.value.index()==0)return false;
    bool finite=std::visit([](const auto& v){using T=std::decay_t<decltype(v)>;if constexpr(std::is_same_v<T,double>)return std::isfinite(v);else if constexpr(std::is_same_v<T,host::ThemePalette>)return std::isfinite(v.hue) && std::isfinite(v.saturation) && std::isfinite(v.brightness) && v.harmony!=host::PaletteHarmony::kUnspecified;else return false;},p.value);
    if(!finite)return false;append(std::move(p));
  }
  if(seq->steps.empty())return false;
  seq->result.total=seq->steps.size();ContinueSpace(seq);return true;
}
void UiSession::ContinueSpace(const std::shared_ptr<SpaceSequence>& seq){
  auto finish=[&](std::string error){seq->result.error=std::move(error);seq->result.ok=seq->result.error.empty();auto done=std::move(seq->done);done(std::move(seq->result));};
  auto s=store_.snapshot();
  if(!commands_ || !s || store_.route()!=BrowserStore::Route::kCore || s->account!=seq->account || s->store!=seq->store || s->generation!=seq->generation){finish("core_account_retired");return;}
  if(seq->result.completed==seq->steps.size()){finish({});return;}
  if(seq->refresh_revision){
    if(!s->stale.empty() || s->revision<seq->refresh_revision){
      if(!seq->waiting){seq->waiting=true;waiting_spaces_.push_back(seq);}return;
    }
    const auto row=std::find_if(s->spaces->spaces.begin(),s->spaces->spaces.end(),[&](const auto& row){return row.id==seq->result.space;});
    if(!seq->expected_space || row==s->spaces->spaces.end() || *row!=*seq->expected_space){finish("core_write_conflict");return;}
    seq->refresh_revision=0;
  }
  auto command=seq->steps[seq->result.completed];
  if(auto* t=std::get_if<host::SetSpaceTheme>(&command.kind))t->space=seq->result.space;
  if(auto* p=std::get_if<host::SetSpacePresentation>(&command.kind))p->space=seq->result.space;
  const bool creating=std::holds_alternative<host::CreateSpace>(command.kind);
  if(!creating && !seq->retries){
    for(const auto& row:s->spaces->spaces)if(row.id==seq->result.space)seq->expected_space=row;
  }
  // The core persists a StaleRevision rejection as a receipt. A subsequent
  // attempt needs a distinct operation, but only after that explicit no-write
  // result and an unchanged target in a fresh view. Never retry unknown work.
  std::string op=seq->operation;
  op[14]^=static_cast<char>(seq->result.completed);
  op[15]^=static_cast<char>(seq->retries);
  std::weak_ptr<int> alive=alive_;
  if(!commands_->Submit(std::move(op),std::move(command),[this,alive,seq,creating](CommandWork::Result result){
      if(alive.expired())return;
      bool ok=result.status==CommandWork::Status::kCompleted && result.outcome;
      if(ok && creating){auto* created=std::get_if<host::Outcome::kSpaceCreated>(&result.outcome->kind);ok=created && !created->id.empty();if(ok)seq->result.space=created->id;}
      else if(ok)ok=result.outcome->kind.index()==host::Outcome::kChanged || result.outcome->kind.index()==host::Outcome::kUnchanged;
      if(!ok){
        const auto* rejection=result.outcome?std::get_if<host::Outcome::kRejected>(&result.outcome->kind):nullptr;
        if(!creating && result.status==CommandWork::Status::kRefused && rejection &&
            rejection->code==host::RejectionCode::kStaleRevision && seq->retries<6 && retry_schedule_){
          ++seq->retries;seq->refresh_revision=result.outcome->revision;
          // Sync can publish several revisions in one burst. Let that burst
          // drain before taking a fresh view, retaining the original target
          // comparison. Back off only a proven no-write rejection, never a
          // create or an uncertain outcome, and bound total delay to 7.75 s.
          const unsigned delay=250u << std::min(seq->retries-1,3u);
          delayed_spaces_.push_back(seq);
          if(retry_schedule_(delay,[this,alive,seq]{
              if(alive.expired() || !seq->done)return;
              std::erase(delayed_spaces_,seq);ContinueSpace(seq);
            }))return;
          std::erase(delayed_spaces_,seq);
        }
        seq->result.error=CommandWork::Failure(result);auto done=std::move(seq->done);done(std::move(seq->result));return;
      }
      ++seq->result.completed;seq->retries=0;seq->expected_space.reset();ContinueSpace(seq);
    }))finish("core_unavailable");
}
bool UiSession::ReorderSpace(std::string operation,std::string space,int index,CommandWork::Done done){
  auto view=Spaces();if(!AvailableSpace(view,space) || !commands_ || !done || index<0)return false;
  host::ReorderSpaces order;
  for(const auto& row:view->spaces)if(row.id!=space)order.spaces.push_back(row.id);
  order.spaces.insert(order.spaces.begin()+std::min(static_cast<size_t>(index),order.spaces.size()),std::move(space));
  host::Command command;command.kind=std::move(order);
  return commands_->Submit(std::move(operation),std::move(command),std::move(done));
}
bool UiSession::SetSpaceTheme(std::string operation,host::SetSpaceTheme theme,CommandWork::Done done){
  if(!AvailableSpace(Spaces(),theme.space) || !commands_ || !done ||
      (theme.pinned && (theme.pinned->theme.empty() || !Text(theme.pinned->theme) || !Text(theme.pinned->resolved_color_hex))))return false;
  host::Command command;command.kind=std::move(theme);
  return commands_->Submit(std::move(operation),std::move(command),std::move(done));
}
bool UiSession::SetSpacePresentation(std::string operation,host::SetSpacePresentation presentation,CommandWork::Done done){
  if(!AvailableSpace(Spaces(),presentation.space) || !commands_ || !done || presentation.value.index()==0)return false;
  host::Command command;command.kind=std::move(presentation);
  return commands_->Submit(std::move(operation),std::move(command),std::move(done));
}
namespace {
bool TabFamilies(const BrowserStore& store){
  auto s=store.snapshot();return store.route()==BrowserStore::Route::kCore && s && s->stale.empty() &&
      s->pins && s->bookmarks && !s->pins->dropped && !s->bookmarks->dropped;
}
bool TabOwner(const StoreSnapshot& s,const model::OwnerKey& owner){
  if(owner.kind==model::OwnerKey::Kind::kApp)return true;
  bool available=false;
  for(const auto& p:s.profiles->profiles)if(p.id==owner.profile)available=p.available && !p.device_only;
  if(!available)return false;
  if(owner.kind==model::OwnerKey::Kind::kProfile || owner.default_space)return true;
  for(const auto& space:s.spaces->spaces)if(space.id==owner.space)return space.profile==owner.profile && space.profile_available;
  return false;
}
std::optional<host::BookmarkDestination> BookmarkTarget(const StoreSnapshot& s,
    const model::OwnerKey& owner,const std::string& parent){
  if(owner.kind!=model::OwnerKey::Kind::kSpace || !TabOwner(s,owner) ||
      !s.bookmarks->trees.contains(owner))return {};
  host::BookmarkDestination target;target.owner=model::SpaceOwnerFor(owner);
  if(parent.empty())target.parent.emplace<host::BookmarkDestination::kUseRoot>();
  else{
    model::OwnerKey actual;const auto* row=s.bookmarks->Find(parent,&actual);
    if(!row || !row->folder || actual!=owner)return {};
    target.parent.emplace<host::BookmarkDestination::kFolder>(parent);
  }
  return target;
}
}
bool UiSession::CreatePin(std::string operation,const std::string& profile,const std::string& space,
    std::string title,std::string url,std::optional<int64_t> index,CommandWork::Done done){
  if(!TabFamilies(store_) || !commands_ || !done || (index && *index<0) ||
      !Text(title) || !Text(url) || url.empty())return false;
  auto s=store_.snapshot();if(s->pins->pending)return false;
  model::OwnerKey owner;
  switch(s->pins->scope){
    case host::PinScope::kApp:owner=model::OwnerKey::App();break;
    case host::PinScope::kProfile:owner=model::OwnerKey::Profile(profile);break;
    case host::PinScope::kSpace:owner=space=="default-space" ? model::OwnerKey::DefaultSpace(profile) : model::OwnerKey::Space(profile,space);break;
    default:return false;
  }
  if(!TabOwner(*s,owner))return false;
  host::CreatePins create;create.owner=model::PinOwnerOf(owner);
  create.scope_generation=s->pins->scope_generation;create.index=index;
  host::NewPin entry;entry.title=std::move(title);entry.url.emplace().kind.emplace<host::UrlInput::kUserText>(std::move(url));
  create.entries.push_back(std::move(entry));host::Command command;command.kind=std::move(create);
  return commands_->Submit(std::move(operation),std::move(command),std::move(done));
}
bool UiSession::CreateTabCell(std::string operation,const std::string& profile,const std::string& space,
    const std::string& parent,const std::vector<model::PaneView>& panes,bool bookmark,
    const std::string& layout,std::optional<int64_t> index,CommandWork::Done done){
  if(!TabFamilies(store_) || !commands_ || !done || panes.empty() || panes.size()>4 ||
      (index && *index<0) || (!layout.empty() && layout!="horizontal" && layout!="vertical") ||
      (panes.size()==1 && !layout.empty()))return false;
  for(const auto& pane:panes)if(pane.url.empty() || !Text(pane.url) || !Text(pane.title))return false;
  const auto s=store_.snapshot();host::Command command;
  if(bookmark){
    const auto owner=space=="default-space"?model::OwnerKey::DefaultSpace(profile):model::OwnerKey::Space(profile,space);
    auto destination=BookmarkTarget(*s,owner,parent);if(!destination)return false;
    host::CreateBookmark create;create.destination=std::move(destination);create.index=index;
    create.url.emplace().kind.emplace<host::UrlInput::kUserText>(panes[0].url);create.title=panes[0].title;create.empty_title=host::EmptyTitle::kUseUrl;
    if(panes.size()>1){
      auto& secondary=create.secondary.emplace();secondary.url.emplace().kind.emplace<host::UrlInput::kUserText>(panes[1].url);
      secondary.title=panes[1].title;if(!layout.empty())secondary.layout=layout;
    }
    for(size_t i=2;i<panes.size();++i){host::ExtraPane extra;extra.url.emplace().kind.emplace<host::UrlInput::kUserText>(panes[i].url);extra.title=panes[i].title;create.extra_panes.push_back(std::move(extra));}
    command.kind=std::move(create);
  }else{
    if(!parent.empty() || s->pins->pending)return false;
    model::OwnerKey owner;
    switch(s->pins->scope){
      case host::PinScope::kApp:owner=model::OwnerKey::App();break;
      case host::PinScope::kProfile:owner=model::OwnerKey::Profile(profile);break;
      case host::PinScope::kSpace:owner=space=="default-space"?model::OwnerKey::DefaultSpace(profile):model::OwnerKey::Space(profile,space);break;
      default:return false;
    }
    if(!TabOwner(*s,owner))return false;
    host::CreatePins create;create.owner=model::PinOwnerOf(owner);create.scope_generation=s->pins->scope_generation;create.index=index;
    for(size_t i=0;i<panes.size();++i){
      host::NewPin pin;pin.title=panes[i].title;pin.url.emplace().kind.emplace<host::UrlInput::kUserText>(panes[i].url);
      if(panes.size()==2)pin.partner=static_cast<uint32_t>(1-i);
      else if(panes.size()>2)for(size_t j=0;j<panes.size();++j)pin.panes.push_back(static_cast<uint32_t>(j));
      if(!layout.empty())pin.layout=layout;create.entries.push_back(std::move(pin));
    }
    command.kind=std::move(create);
  }
  return commands_->Submit(std::move(operation),std::move(command),std::move(done));
}
bool UiSession::CreateBookmark(std::string operation,model::OwnerKey owner,
    std::string parent,std::string title,std::string url,bool folder,
    std::optional<int64_t> index,CommandWork::Done done){
  if(!TabFamilies(store_) || !commands_ || !done || (index && *index<0) ||
      !Text(title) || !Text(url) || (folder ? title.empty() || !url.empty() : url.empty()))return false;
  auto destination=BookmarkTarget(*store_.snapshot(),owner,parent);if(!destination)return false;
  host::Command command;
  if(folder){
    host::CreateFolder value;value.title=std::move(title);value.destination=std::move(destination);value.index=index;command.kind=std::move(value);
  }else{
    host::CreateBookmark value;value.title=std::move(title);value.url.emplace().kind.emplace<host::UrlInput::kUserText>(std::move(url));
    value.empty_title=host::EmptyTitle::kUseUrl;value.destination=std::move(destination);value.index=index;command.kind=std::move(value);
  }
  return commands_->Submit(std::move(operation),std::move(command),std::move(done));
}
bool UiSession::CloneBookmark(std::string operation,const std::string& id,
    model::OwnerKey destination,std::string parent,std::optional<int64_t> index,CommandWork::Done done){
  if(!TabFamilies(store_) || !commands_ || !done || (index && *index<0))return false;
  const auto s=store_.snapshot();model::OwnerKey source;
  const auto* row=s->bookmarks->Find(id,&source);
  if(!row || !TabOwner(*s,source))return false;
  auto target=BookmarkTarget(*s,destination,parent);if(!target)return false;
  host::CloneBookmarks clone;clone.source=model::SpaceOwnerFor(source);
  clone.destination=std::move(target);clone.index=index;
  // The immutable tree is already in pre-order. Include the entire selected
  // subtree, preserving assets/panes/overrides in one kernel transaction.
  std::set<std::string> selected;
  for(const auto& node:s->bookmarks->Of(source)){
    if(node.id!=id && !selected.contains(node.parent))continue;
    if(clone.rows.size()==1000)return false;
    selected.insert(node.id);host::ClonedRow copy;copy.id=node.id;copy.whole=node.folder;
    clone.rows.push_back(std::move(copy));
  }
  if(clone.rows.empty())return false;
  host::Command command;command.kind=std::move(clone);
  return commands_->Submit(std::move(operation),std::move(command),std::move(done));
}
bool UiSession::DuplicateBookmark(std::string operation,const std::string& id,
    std::shared_ptr<CloneHistory> history,CommandWork::Done done){
  if(!history || history->ready || history->pending || !done || !TabFamilies(store_))return false;
  const auto s=store_.snapshot();model::OwnerKey owner;
  const auto* row=s->bookmarks->Find(id,&owner);if(!row)return false;
  history->account=s->account;history->generation=s->generation;history->store=s->store;
  history->source=id;history->owner=owner;history->parent=row->parent;history->index=0;
  for(const auto& sibling:s->bookmarks->Of(owner)){
    if(sibling.parent==row->parent)++history->index;
    if(sibling.id==id)break;
  }
  history->expected=s->bookmarks->trees.at(owner);history->ready=true;
  const bool submitted=ReplayBookmarkClone(std::move(operation),history,true,std::move(done));
  if(!submitted)history->ready=false;
  return submitted;
}
bool UiSession::ReplayBookmarkClone(std::string operation,std::shared_ptr<CloneHistory> history,
    bool redo,CommandWork::Done done){
  if(!history || !history->ready || history->pending || history->applied==redo ||
      !done || !TabFamilies(store_))return false;
  auto s=store_.snapshot();
  const auto tree=s->bookmarks->trees.find(history->owner);
  if(s->account!=history->account || s->generation!=history->generation || s->store!=history->store ||
      tree==s->bookmarks->trees.end() || tree->second!=history->expected)return false;
  history->pending=true;
  auto completed=[this,history,redo,done=std::move(done)](CommandWork::Result result){
    history->pending=false;
    if(result.status==CommandWork::Status::kCompleted && result.outcome){
      const auto view=store_.snapshot();
      // A later publication may already contain somebody else's edits to
      // the new subtree. Do not adopt those edits into an undo deletion.
      history->ready=view && view->revision==result.outcome->revision && TabFamilies(store_);
      if(redo){
        const auto* ids=std::get_if<host::Outcome::kCreated>(&result.outcome->kind);
        history->ready=history->ready && ids && !ids->ids.empty();
        if(history->ready){
          std::set<std::string> unique;
          for(const auto& id:ids->ids){
            model::OwnerKey owner;const auto* row=view->bookmarks->Find(id,&owner);
            if(!row || owner!=history->owner || !unique.insert(id).second ||
                std::ranges::any_of(history->expected.nodes,[&](const auto& old){return old.id==id;})){
              history->ready=false;break;
            }
          }
          if(history->ready)history->copy=ids->ids.front();
        }
      }else{
        history->ready=history->ready && result.outcome->kind.index()==host::Outcome::kChanged;
      }
      if(history->ready){
        const auto found=view->bookmarks->trees.find(history->owner);
        history->ready=found!=view->bookmarks->trees.end();
        if(history->ready){history->expected=found->second;history->applied=redo;}
      }
    }
    done(std::move(result));
  };
  bool submitted=redo ? CloneBookmark(std::move(operation),history->source,history->owner,
      history->parent,history->index,std::move(completed)) :
      DeleteTab(std::move(operation),history->copy,std::move(completed));
  if(!submitted)history->pending=false;
  return submitted;
}
bool UiSession::MoveBookmark(std::string operation,const std::string& id,
    model::OwnerKey destination,std::string parent,std::optional<int64_t> index,CommandWork::Done done){
  if(!TabFamilies(store_) || !commands_ || !done || (index && *index<0))return false;
  const auto s=store_.snapshot();model::OwnerKey source;
  const auto* row=s->bookmarks->Find(id,&source);
  if(!row || !TabOwner(*s,source))return false;
  auto target=BookmarkTarget(*s,destination,parent);if(!target)return false;
  // Refuse cycles before dispatch; the revision-bound kernel command repeats
  // validation. Never implement a move as a local delete followed by a create.
  for(std::string ancestor=parent;!ancestor.empty();){
    if(ancestor==id)return false;
    const auto* above=s->bookmarks->Find(ancestor,nullptr);if(!above)return false;
    ancestor=above->parent;
  }
  host::MoveBookmarks move;move.ids={id};move.source=model::SpaceOwnerFor(source);
  move.destination=std::move(target);move.index=index;
  host::Command command;command.kind=std::move(move);
  return commands_->Submit(std::move(operation),std::move(command),std::move(done));
}
bool UiSession::EditBookmarkPanes(std::string operation,const std::string& id,
    const std::vector<model::PaneView>& panes,CommandWork::Done done){
  if(!TabFamilies(store_) || !commands_ || !done || panes.empty() || panes.size()>4)return false;
  for(const auto& pane:panes)if(pane.url.empty() || !Text(pane.url) || !Text(pane.title))return false;
  const auto s=store_.snapshot();model::OwnerKey owner;
  const auto* row=s->bookmarks->Find(id,&owner);
  if(!row || row->folder || !TabOwner(*s,owner))return false;
  host::EditBookmark edit;edit.id=id;edit.owner=model::SpaceOwnerFor(owner);edit.empty_title=host::EmptyTitle::kUseUrl;
  if(panes[0].url!=row->url){
    edit.url.emplace().kind.emplace<host::UrlInput::kUserText>(panes[0].url);
    edit.asset.emplace().kind.emplace<host::AssetPatch::kClear>();
  }
  if(!panes[0].title.empty() && panes[0].title!=row->title)edit.title=panes[0].title;
  if(panes.size()==1){
    edit.secondary_url.emplace().kind.emplace<host::UrlPatch::kClear>();
    edit.secondary_title.emplace().kind.emplace<host::TextPatch::kClear>();
    edit.secondary_asset.emplace().kind.emplace<host::AssetPatch::kClear>();
    edit.layout.emplace().kind.emplace<host::TextPatch::kClear>();
  }else{
    if(row->panes.empty() || panes[1].url!=row->panes[0].url){
      edit.secondary_url.emplace().kind.emplace<host::UrlPatch::kSet>().kind.emplace<host::UrlInput::kUserText>(panes[1].url);
      edit.secondary_asset.emplace().kind.emplace<host::AssetPatch::kClear>();
    }
    if(panes[1].title.empty())edit.secondary_title.emplace().kind.emplace<host::TextPatch::kClear>();
    else edit.secondary_title.emplace().kind.emplace<host::TextPatch::kSet>(panes[1].title);
  }
  if(panes.size()>2){
    auto& extra=edit.extra_panes.emplace().kind.emplace<host::ExtraPanesPatch::kSet>();
    for(size_t i=2;i<panes.size();++i){
      host::ExtraPane pane;pane.url.emplace().kind.emplace<host::UrlInput::kUserText>(panes[i].url);
      if(!panes[i].title.empty())pane.title=panes[i].title;
      extra.panes.push_back(std::move(pane));
    }
  }else edit.extra_panes.emplace().kind.emplace<host::ExtraPanesPatch::kClear>();
  host::Command command;command.kind=std::move(edit);
  return commands_->Submit(std::move(operation),std::move(command),std::move(done));
}
bool UiSession::SetPinSplit(std::string operation,const std::string& id,
    const std::vector<std::string>& panes,std::optional<std::string> layout,CommandWork::Done done){
  if(!TabFamilies(store_) || !commands_ || !done || panes.empty() || panes.size()>4 ||
      (layout && *layout!="vertical" && *layout!="horizontal"))return false;
  auto s=store_.snapshot();const auto* pin=s->pins->Find(id);
  if(!pin || !TabOwner(*s,pin->owner) || s->pins->pending)return false;
  std::set<std::string> unique(panes.begin(),panes.end());
  if(unique.size()!=panes.size() || !unique.contains(id))return false;
  for(const auto& member:panes){const auto* peer=s->pins->Find(member);if(!peer || peer->owner!=pin->owner)return false;}
  host::SetPinSplit split;split.id=id;split.owner=model::PinOwnerOf(pin->owner);split.scope_generation=s->pins->scope_generation;
  if(panes.size()==1)split.split.emplace<host::SetPinSplit::kUnsplit>();
  else if(panes.size()==2)split.split.emplace<host::SetPinSplit::kPartner>(panes[0]==id?panes[1]:panes[0]);
  else split.split.emplace<host::SetPinSplit::kPanes>().ids=panes;
  if(layout)split.layout.emplace().kind.emplace<host::TextPatch::kSet>(*layout);
  host::Command command;command.kind=std::move(split);
  return commands_->Submit(std::move(operation),std::move(command),std::move(done));
}
bool UiSession::EditTab(std::string operation,const std::string& id,TabEdit edit,CommandWork::Done done){
  if(!TabFamilies(store_) || !commands_ || !done || (!edit.title && !edit.url && !edit.icon && !edit.layout))return false;
  for(const auto* text:{&edit.title,&edit.url,&edit.icon,&edit.layout})if(*text && !Text(**text))return false;
  if(edit.url && edit.url->empty())return false;
  if(edit.layout && *edit.layout!="vertical" && *edit.layout!="horizontal")return false;
  auto s=store_.snapshot();host::Command command;
  if(const auto* pin=s->pins->Find(id)){
    if(edit.layout && !edit.title && !edit.url && !edit.icon){
      auto panes=pin->panes;
      if(panes.empty()){panes.push_back(id);if(!pin->partner.empty())panes.push_back(pin->partner);}
      if(panes.size()<2)return false;
      return SetPinSplit(std::move(operation),id,panes,std::move(edit.layout),std::move(done));
    }
    if(!TabOwner(*s,pin->owner) || edit.icon || edit.layout || s->pins->pending)return false;
    host::EditPin value;value.id=id;value.owner=model::PinOwnerOf(pin->owner);value.scope_generation=s->pins->scope_generation;value.title=std::move(edit.title);
    if(edit.url)value.url.emplace().kind.emplace<host::UrlInput::kUserText>(*edit.url);
    command.kind=std::move(value);
  }else{
    model::OwnerKey owner;const auto* bookmark=s->bookmarks->Find(id,&owner);
    if(!bookmark || !TabOwner(*s,owner) || (bookmark->folder && edit.url) ||
        (edit.icon && !bookmark->folder) || (edit.layout && bookmark->panes.empty()))return false;
    host::EditBookmark value;value.id=id;value.owner=model::SpaceOwnerFor(owner);value.title=std::move(edit.title);value.icon=std::move(edit.icon);value.empty_title=host::EmptyTitle::kUseUrl;
    if(edit.url)value.url.emplace().kind.emplace<host::UrlInput::kUserText>(*edit.url);
    if(edit.layout)value.layout.emplace().kind.emplace<host::TextPatch::kSet>(*edit.layout);
    command.kind=std::move(value);
  }
  return commands_->Submit(std::move(operation),std::move(command),std::move(done));
}
bool UiSession::DeleteTab(std::string operation,const std::string& id,CommandWork::Done done){
  if(!TabFamilies(store_) || !commands_ || !done)return false;
  auto s=store_.snapshot();host::Command command;
  if(const auto* pin=s->pins->Find(id)){
    if(!TabOwner(*s,pin->owner) || s->pins->pending)return false;
    host::DeletePin value;value.id=id;value.owner=model::PinOwnerOf(pin->owner);value.scope_generation=s->pins->scope_generation;command.kind=std::move(value);
  }else{
    model::OwnerKey owner;const auto* bookmark=s->bookmarks->Find(id,&owner);
    if(!bookmark || !TabOwner(*s,owner))return false;
    host::DeleteBookmarks value;value.ids={id};value.owner=model::SpaceOwnerFor(owner);command.kind=std::move(value);
  }
  return commands_->Submit(std::move(operation),std::move(command),std::move(done));
}
std::optional<UiSession::HostCallbacks> UiSession::BindQueued(
    std::string account,uint64_t generation,ProfileWork::Post worker,Dispatch dispatch){
  if(!worker || !dispatch)return {};
  std::weak_ptr<int> alive=alive_;
  auto binding=std::make_shared<int>(0);std::weak_ptr<int> current=binding;
  auto post=[worker=std::move(worker),dispatch,alive,current](host::Submission request,ProfileWork::Admission answer){
    if(alive.expired() || current.expired())return false;
    return worker(std::move(request),[dispatch,alive,current,answer=std::move(answer)](bool ok,uint64_t ticket){
      dispatch([alive,current,answer,ok,ticket]{if(!alive.expired() && !current.expired())answer(ok,ticket);});
    });
  };
  if(!Bind(account,generation,std::move(post)))return {};
  queued_binding_=std::move(binding);
  HostCallbacks callbacks;
  callbacks.view=[this,alive,current,dispatch,account,generation](std::shared_ptr<const StoreSnapshot> view){
    dispatch([this,alive,current,account,generation,view=std::move(view)]{
      if(!alive.expired() && !current.expired() && view && view->account==account && view->generation==generation)
        Install(view);
    });
  };
  callbacks.event=[this,alive,current,dispatch,account,generation](const host::Event& event){
    // Copy only the completion; effects and secrets belong to the runtime's
    // separate effect handler and must never enter this UI publication queue.
    auto* completed=std::get_if<host::Event::kCompleted>(&event.kind);
    if(!completed)return;
    dispatch([this,alive,current,account,generation,completed=*completed]{
      if(alive.expired() || current.expired())return;
      auto s=store_.snapshot();
      if(s && s->account==account && s->generation==generation)
        Completed(account,generation,s->store,completed);
    });
  };
  return callbacks;
}
bool UiSession::Bind(std::string account,uint64_t generation,ProfileWork::Post post){
  if(!post || profiles_ || commands_ || !store_.Bind(std::move(account),generation))return false;
  post_=std::move(post);return true;
}
bool UiSession::Install(std::shared_ptr<const StoreSnapshot> snapshot){
  if(!store_.Install(std::move(snapshot)))return false;
  if(store_.route()==BrowserStore::Route::kCore && !profiles_){
    std::weak_ptr<int> alive=alive_;
    auto committed=[this,alive]{if(!alive.expired()){auto callback=committed_;if(callback)callback();}};
    profiles_=std::make_unique<ProfileWork>(store_,post_,committed);
    commands_=std::make_unique<CommandWork>(store_,post_,committed);
  }
  std::weak_ptr<int> alive=alive_;
  if(profiles_)profiles_->ViewChanged();
  if(alive.expired())return true;
  if(commands_)commands_->ViewChanged();
  if(alive.expired())return true;
  auto waiting=std::move(waiting_spaces_);waiting_spaces_.clear();
  for(auto& seq:waiting){seq->waiting=false;ContinueSpace(seq);if(alive.expired())return true;}
  if(!alive.expired()){auto changed=changed_;if(changed)changed();}
  return true;
}
void UiSession::Completed(const std::string& account,uint64_t generation,
                          const std::string& store,const host::Completed& completed){
  auto s=store_.snapshot();
  if(!s || s->account!=account || s->generation!=generation || s->store!=store ||
      store_.route()!=BrowserStore::Route::kCore)return;
  std::weak_ptr<int> alive=alive_;
  if(profiles_)profiles_->Completed(completed);
  if(alive.expired())return;
  s=store_.snapshot();
  if(!s || s->account!=account || s->generation!=generation || s->store!=store ||
      store_.route()!=BrowserStore::Route::kCore)return;
  if(commands_)commands_->Completed(completed);
}
void UiSession::Retire(){
  queued_binding_.reset();
  Trace("UI session retired");
  store_.Retire();post_={};
  // Callbacks can destroy this session or remount it. Nothing below accesses
  // members after the first callback, and old tickets stay in detached owners.
  auto profiles=std::move(profiles_);auto commands=std::move(commands_);
  auto waiting=std::move(waiting_spaces_);waiting_spaces_.clear();
  auto delayed=std::move(delayed_spaces_);delayed_spaces_.clear();
  auto changed=changed_;std::weak_ptr<int> alive=alive_;
  if(profiles)profiles->Retire();
  if(commands)commands->Retire();
  for(auto& seq:waiting){seq->result.error="core_account_retired";auto done=std::move(seq->done);done(std::move(seq->result));}
  for(auto& seq:delayed){seq->result.error="core_account_retired";auto done=std::move(seq->done);done(std::move(seq->result));}
  if(!alive.expired() && changed)changed();
}
}
