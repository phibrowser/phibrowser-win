# Window Undo / Redo (Space Undo)

The Windows port of the Mac's Space Undo (phibrowser-mac `docs/space-undo.md`,
Kai's `6d0f48c1`, `cc6bc6f5`, `4beb6472`, `280b18cf`), PHI-2360.

Ctrl+Z undoes and Ctrl+Shift+Z or Ctrl+Y redoes tab, pin, bookmark, group and
Space gestures. The ⋯ menu's two rows under Clear all tabs do the same and
name the step: "Undo Close Tab", "Redo Move Tabs (Work)". Each window has
one history across all the Spaces it shows. When a step belongs to another
Space, the row names that Space and one Ctrl+Z switches the window there
first. A step whose target changed since (deleted or moved elsewhere) is
dropped, and a toast says "Can't undo … It changed since then."

The keys reach the page first, so a web app keeps its own Ctrl+Z. A native
text field (the address field, an inline rename) keeps its own Undo too.

## What is recorded

| Gesture | Undo | Redo |
| --- | --- | --- |
| Close a tab (Ctrl+W, the row's close box, the menu), several tabs (a selection's Close Tabs, Close Other Tabs, Close Tabs Above / Below), a tab group (its menu's Close Group), or Clear All Tabs | Reopens the tabs unloaded, in place, with their groups and fully closed splits | Closes the tabs the Undo reopened. Clear All Tabs runs a fresh cleanup (the page on screen stays) |
| Pin or unpin a tab or a split (drag, menu), a selection dragged into the pinned grid | Puts the tabs back in the list where they were, or the pin back where it was, with its binding | Repeats it |
| Reorder pins, tabs (one, a split, or a dragged selection), including into or out of a group | Puts each tab back after the tab it followed, in the group it was in | Moves them again |
| Tab group menus: Add to New Group, Add to Group, Move to New Group, Remove from Group, Ungroup, Rename Group, the group colour; a selection's Add Tabs to New Group / Move Tabs to Group | Puts the tabs back in the groups they were in, recreating a group that closed since, and the old title and colour | Repeats the change |
| Add a bookmark or folder (Ctrl+D, menus, drag, a selection's Add to Bookmarks / Add to Folder / New Folder as one step) | Deletes it; a tab it bound stays as a plain tab | Creates it again (a new guid) |
| Delete bookmarks or folders (sidebar, a selection's Delete N Items, the bookmark manager) | Recreates them in place with their subtrees, folder icons and favicons | Deletes them again |
| Rename a pin, bookmark or folder; change a pin's or folder's icon; edit a pin's or bookmark's address; Replace URL (and Title) with Current Page as one step | Restores the old values | Applies the new ones |
| Reorder bookmarks or move them into another folder (sidebar, bookmark bar, bookmark manager, Add to Folder) | Moves them back | Moves them again |
| Move between sections: tabs into pins or bookmarks, a pin into bookmarks, a bookmark into pins, an open or closed bookmark or pin into the tab list | Puts the rows and the live tabs back, bindings included | Moves them again |
| Move tabs to another Space (tab menu, a selection's Move to Space, a drop on a Space pip) | Moves them back to their Space and their places; the window follows | Moves them again |
| Move bookmarks **and folders** to another Space (bookmark menu, a selection, the bookmark manager) | Puts each back in its folder and place, a folder with everything in it | Moves them again |
| **Windows only** (JX's call, 2026-12-10; the Mac records no tab opening): open a new tab on purpose (Ctrl+T, the sidebar's New Tab row or the strip's + button, the address field opening a new tab: Ctrl+Enter, a suggestion opened in a new tab, the omnibox new-tab mode's commit) | Closes it, while it still shows the page it settled on after opening (a new-tab page, or the page the address field opened). A tab the user navigated since stays open and the step drops with the can't-undo toast. Tabs pages open (links, `window.open`), restore, session and migration record nothing | Reopens it in place, in the same Space |
| Delete a Space (⋯ Spaces ▸ Delete Space…, the pip menu, Settings) | Recreates the Space and switches the window to it, with its name, icon, colour, theme, palette, place, URL rules, Space-scoped pins and bookmarks; its open tabs stay closed (the delete prompt says so) | Asks for confirmation, then deletes the recreated Space again; Cancel keeps the Space and the Redo step |

Ctrl+Z after a click on the sidebar list reaches this history even when the
new-tab page's search field had the keyboard: the press takes the keyboard
off that field, as a click in the Mac's sidebar outline makes it the first
responder (`PhiShellWindow::TakeKeyboardForSidebarPress`). A web page keeps
its focus on such a click, and so does the address field.

A multi-selection's batch is one step (PHI-2360): every row a Move to Space,
Delete N Items, Add to Bookmarks, group action or selection drag touches
comes back with one Ctrl+Z.

Not recorded, as on the Mac: closes of pinned and bookmark tabs (their cell
stays), split pane rearrangements, collapsing a group, Clone to Space,
Duplicate, Open as Split, agent and harness verbs, and the Library. In an
Incognito Space only tab closes record; an incognito window keeps its closes
(it kept its Clear All Tabs Undo before).

## Design

The Mac records one command object per gesture kind. Windows records what a
gesture changed instead (`client/phi_space_undo.h`):

* `PhiCoordinator::BeginUndoGesture` reads the stored rows of the Spaces the
  gesture may touch (the window's Space and, for a move, the target) and the
  tab strips of their browsers. `EndUndoGesture` reads them again, plus any
  Space or window a row or tab went to, and `PhiDiffUndoState` keeps the
  rows that differ, the stored parents whose order changed and the tabs
  outside the longest common strip order (or with a changed group, binding
  or window).
* `SidebarHost::Apply` wraps the commands that change rows, groups or the
  order on its own. Gestures made of several calls (menus, a selection's
  batch, the bookmark manager, a selection drag) wrap them in one
  `PhiUndoScope`; nested gestures join the outermost.
* `ApplyUndoDelta` drives those rows and tabs to either side: rows are
  recreated parents first, changed, re-homed to their Space
  (`MoveBookmarksToSpace`) or removed; tabs are moved back between windows,
  reopened (`RestoreTabs`), retagged, regrouped and put after the tab they
  followed. Undo and Redo are the same engine in two directions.
* Recreated rows, tabs and groups get new ids; `PhiUndoIds` maps old ids to
  the newest, so older steps still find them.
* Tab closes stay on the Clear All Tabs batches (`PhiClearTabsHistory`),
  which register only once Chromium confirms a removal (a page's
  beforeunload can refuse). The window history holds the batch's serial.
* `PhiWindowUndo` keeps at most 50 steps per window; a new step clears the
  redo stack; closing a window drops its history; deleting a Space drops
  its steps from every window.

## Known gaps

* A reopened tab gets its URL and title back, not its back/forward history:
  the framework's `RestoreTabs` takes no Recently Closed entry from the
  client (the Mac passes `restoreEntryId`). Needs a fork export.
* A tab moved to a Space with no open window is reopened there by URL; Undo
  reopens it in its old place but the copy in the target Space stays.
* Group Overview has no rename or colour on Windows, so nothing there to
  record; a whole group dragged is not a Windows gesture.
* Editing a split cell's panes (the split editor) is not recorded (the Mac
  does not record it either).
* A restored Space is a new Space for sync and does not take back the
  default role (as on the Mac).
