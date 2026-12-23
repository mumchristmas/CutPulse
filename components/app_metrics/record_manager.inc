/* Part of history.c. Only the disk task accesses these snapshots. Keep
 * lightweight IDs for the whole directory, full metadata only for visible
 * rows and the exact revisions explicitly selected by the user. */
static struct {
  unsigned *ids, count, return_id, page, review_page;
  wm_file_t *picks;
  unsigned n, capacity;
  bool multi;
} manager;

static void manager_clear(void) {
  free(manager.ids);
  free(manager.picks);
  memset(&manager, 0, sizeof manager);
}
static int newest_first(const void *x, const void *y) {
  unsigned a1 = *(const unsigned *)x, b1 = *(const unsigned *)y;
  return (a1 < b1) - (a1 > b1);
}
static enum wm_result manager_scan(void) {
  manager.count = 0;
  free(manager.ids);
  manager.ids = NULL;
  enum wm_result result = available();
  if (result != WM_OK)
    return result;
  DIR *dir = opendir(a.dir);
  if (!dir)
    return WM_IO;
  unsigned cap = 0;
  struct dirent *e;
  while ((e = readdir(dir))) {
    unsigned id = file_id(e->d_name);
    if (!id)
      continue;
    if (manager.count == cap) {
      cap = cap ? cap * 2 : 32;
      unsigned *next = ALLOC(cap, sizeof(*next));
      if (!next) {
        result = WM_IO;
        break;
      }
      if (manager.count)
        memcpy(next, manager.ids, manager.count * sizeof(*next));
      free(manager.ids);
      manager.ids = next;
    }
    manager.ids[manager.count++] = id;
  }
  closedir(dir);
  if (manager.count)
    qsort(manager.ids, manager.count, sizeof(*manager.ids), newest_first);
  return result;
}

static unsigned picked(unsigned id) {
  for (unsigned i = 0; i < manager.n; i++)
    if (manager.picks[i].id == id)
      return i;
  return manager.n;
}
static bool toggle_pick(const wm_file_t *file) {
  if (!file->id || !file->revision[0])
    return false;
  unsigned i = picked(file->id);
  if (i < manager.n) {
    --manager.n;
    memmove(manager.picks + i, manager.picks + i + 1,
            (manager.n - i) * sizeof(*manager.picks));
  } else {
    if (manager.n == manager.capacity) {
      unsigned cap = manager.capacity ? manager.capacity * 2 : 8;
      wm_file_t *p = ALLOC(cap, sizeof(*p));
      if (!p)
        return false;
      if (manager.n)
        memcpy(p, manager.picks, manager.n * sizeof(*p));
      free(manager.picks);
      manager.picks = p;
      manager.capacity = cap;
    }
    manager.picks[manager.n++] = *file;
  }
  return true;
}

static void manager_show(bool review, enum wm_result result, unsigned removed) {
  wm_history_t *h = &a.ui;
  unsigned count = review ? manager.n : manager.count;
  unsigned pages = (count + 3) / 4;
  unsigned *page = review ? &manager.review_page : &manager.page;
  if (*page >= pages)
    *page = pages ? pages - 1 : 0;
  *h = (wm_history_t){.serial = h->serial,
                      .stage = review ? H_CONFIRM : H_JOBS,
                      .disk = a.disk,
                      .pages = pages,
                      .page = *page,
                      .multi = manager.multi,
                      .selected = manager.n,
                      .removed = removed,
                      .result = result,
                      .total = count};
  for (unsigned i = 0; i < manager.n; i++)
    h->selected_bytes += manager.picks[i].bytes;
  for (unsigned i = 0; i < 4 && 4 * *page + i < count; i++) {
    unsigned at = 4 * *page + i;
    wm_file_t *file = &h->files[i];
    if (review) {
      *file = manager.picks[at];
    } else {
      unsigned id = manager.ids[at];
      enum wm_result found = describe(id, file);
      if (found != WM_OK) {
        *file = (wm_file_t){.id = id};
        if (h->result == WM_OK)
          h->result = found;
      }
      h->checked[i] = picked(id) < manager.n;
    }
  }
  publish();
}

static void manage(enum wm_hcmd cmd) {
  wm_history_t *h = &a.ui;
  enum wm_result result = WM_OK;
  if (cmd == H_MANAGE && h->stage == H_TOOLS) {
    manager_clear();
    manager.return_id = h->job;
    clear(&a.read);
    free(a.view);
    a.view = NULL;
    manager_show(false, manager_scan(), 0);
    return;
  }
  bool confirm = h->stage == H_CONFIRM;
  if (!confirm && h->stage != H_JOBS)
    return;
  if (cmd == H_LIST_UP || cmd == H_LIST_DOWN) {
    unsigned *page = confirm ? &manager.review_page : &manager.page;
    if (cmd == H_LIST_UP && *page)
      --*page;
    if (cmd == H_LIST_DOWN && *page + 1 < h->pages)
      ++*page;
    manager_show(confirm, WM_OK, 0);
    return;
  }
  if (confirm) {
    if (cmd == H_CANCEL) {
      if (!manager.multi)
        manager.n = 0;
      manager_show(false, WM_OK, 0);
    } else if (cmd == H_CONFIRM_DELETE && manager.n) {
      /* A second touch cannot reuse the confirmation generation. */
      h->stage = H_DELETING;
      publish();
      unsigned removed = 0;
      result = remove_locked(manager.picks, manager.n, &removed);
      manager.n = 0;
      manager.multi = false;
      enum wm_result refreshed = manager_scan();
      manager_show(false, result == WM_OK ? refreshed : result, removed);
    }
    return;
  }
  if (cmd == H_LIST_EXIT) {
    unsigned id = manager.return_id;
    bool exists = false;
    for (unsigned j = 0; j < manager.count; ++j)
      if (manager.ids[j] == id)
        exists = true;
    manager_clear();
    id = exists ? id : a.newest;
    if (a.active && id == a.w.index.id)
      id = find_job(id, 0);
    open_job(id);
    return;
  }
  if (cmd == H_MULTI) {
    manager.multi = !manager.multi;
    manager.n = 0;
    if (!manager.multi || !manager.count)
      result = manager_scan();
  } else if (cmd == H_REVIEW && manager.multi && manager.n) {
    confirm = true;
  } else if (cmd == H_MARK_PAGE && manager.multi) {
    bool all = true;
    for (unsigned i = 0; i < 4; ++i)
      if (h->files[i].revision[0] && !h->checked[i])
        all = false;
    for (unsigned i = 0; i < 4; ++i) {
      wm_file_t *file = &h->files[i];
      if (file->revision[0] && all == h->checked[i] && !toggle_pick(file)) {
        result = WM_IO;
        break;
      }
    }
  } else {
    bool trash = cmd >= H_DELETE0 && cmd <= H_DELETE3;
    if (!trash && !(cmd >= H_ROW0 && cmd <= H_ROW3))
      return;
    unsigned i = cmd - (trash ? H_DELETE0 : H_ROW0);
    wm_file_t *file = &h->files[i];
    if (!file->id || !file->revision[0])
      return;
    if (manager.multi) {
      if (!toggle_pick(file))
        result = WM_IO;
    } else if (trash) {
      manager.n = 0;
      if (!toggle_pick(file))
        result = WM_IO;
      else
        confirm = true;
    } else {
      wm_file_t live;
      result = match_file(file->id, file->revision, &live);
      if (result == WM_OK) {
        unsigned id = file->id;
        manager_clear();
        open_job(id);
        return;
      }
      manager_scan();
    }
  }
  if (confirm)
    manager.review_page = 0;
  manager_show(confirm, result, 0);
}
