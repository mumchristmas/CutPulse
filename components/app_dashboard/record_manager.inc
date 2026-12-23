/* The application menu and modal confirmation share the disk task's
 * immutable view. No filesystem calls or long waits in a touch callback. */
static void file_size_text(char size[24], unsigned bytes) {
  unsigned divisor = bytes >= (1u << 20) ? (1u << 20) : 1024u;
  unsigned tenths = (unsigned)(((uint64_t)bytes * 10 + divisor / 2) / divisor);
  snprintf(size, 24, "%u.%u %s", tenths / 10, tenths % 10,
           divisor == 1024 ? "KB" : "MB");
}

static void file_caption(const wm_file_t *f, char name[64]) {
  if (!caption(name, f->name))
    snprintf(name, 64, "任务 %03u", f->id);
}

static void manager_menu(dashboard_t *d) {
  const wm_history_t *h = &d->hist;
  static const unsigned lines[] = {B(LIBROW0), B(LIBROW1), B(LIBROW2),
                                   B(LIBROW3)};
  static const unsigned numbers[] = {B(JOBNO0), B(JOBNO1), B(JOBNO2),
                                     B(JOBNO3)};
  static const unsigned names[] = {B(JOBTITLE0), B(JOBTITLE1), B(JOBTITLE2),
                                   B(JOBTITLE3)};
  static const unsigned meta[] = {B(JOBMETA0), B(JOBMETA1), B(JOBMETA2),
                                  B(JOBMETA3)};
  static const unsigned bg[] = {B(TRASH0BG), B(TRASH1BG), B(TRASH2BG),
                                B(TRASH3BG)};
  static const unsigned fg[] = {B(TRASHLABEL0), B(TRASHLABEL1), B(TRASHLABEL2),
                                B(TRASHLABEL3)};
  char size[24], name[64];
  if (h->multi)
    label(d, B(MULTITXT), "删除所选 (%u)", h->selected);
  else
    label(d, B(MULTITXT), "多选");
  tint(d, B(MGRMULTIBG),
       !h->multi     ? 0x16413d
       : h->selected ? 0xa33838
                     : 0x27333e);
  label(d, B(MGRRETURN), "%s", h->multi ? "取消多选" : "返回记录");
  show(d, B(SELPAGE), h->multi && h->total);
  bool all = true;
  for (unsigned k = 0; k < 4; k++) {
    const wm_file_t *f = h->files + k;
    show(d, lines[k], f->id != 0);
    if (!f->id)
      continue;
    bool ok = f->revision[0] != 0;
    bool picked = h->checked[k];
    if (ok && !picked)
      all = false;
    file_size_text(size, f->bytes);
    file_caption(f, name);
    label(d, numbers[k], "#%03u", f->id);
    label(d, names[k], "%s", ok ? name : "记录已变化");
    if (!ok)
      label(d, meta[k], "请重新打开");
    else if (f->partial)
      label(d, meta[k], "未完成   %u 帧   %s", f->frames, size);
    else
      label(d, meta[k], "%u 帧   %u 点   %s", f->frames, f->points, size);
    tint(d, bg[k],
         !ok         ? 0x21313c
         : !h->multi ? 0x56252a
         : picked    ? 0x116653
                     : 0x253749);
    label(d, fg[k], "%s",
          !ok         ? "--"
          : !h->multi ? "删除"
          : picked    ? "已选"
                      : "选择");
  }
  label(d, B(SELPAGETXT), "%s", all ? "取消本页选择" : "全选本页");
  if (h->removed && h->result != WM_OK)
    label(d, B(MGRINFO), "已删除 %u 份   部分失败", h->removed);
  else if (h->result == WM_FILE_BUSY)
    label(d, B(MGRINFO), "%s",
          wm_history_recording() ? "请先结束采集" : "存储繁忙   请稍后重试");
  else if (h->result == WM_STALE || h->result == WM_MISSING)
    label(d, B(MGRINFO), "记录已变化   请重新选择");
  else if (h->result != WM_OK)
    label(d, B(MGRINFO), "操作失败   请稍后重试");
  else if (h->removed)
    label(d, B(MGRINFO), "已删除 %u 份   余 %u MB", h->removed, h->free_mb);
  else if (!h->total)
    label(d, B(MGRINFO), "暂无加工记录");
  else if (h->multi) {
    file_size_text(size, h->selected_bytes);
    label(d, B(MGRINFO), "已选 %u 份   共 %s", h->selected, size);
  } else
    label(d, B(MGRINFO), "共 %u 份   余 %u MB", h->total, h->free_mb);
  if (h->pages)
    label(d, B(MGRPAGES), "第 %u / %u 页", h->page + 1, h->pages);
  else
    label(d, B(MGRPAGES), "");
}

static void review_menu(dashboard_t *d) {
  const wm_history_t *h = &d->hist;
  static const unsigned rows[] = {B(REVIEW0), B(REVIEW1), B(REVIEW2),
                                  B(REVIEW3)};
  char size[24], name[64];
  bool deleting = h->stage == H_DELETING;
  file_size_text(size, h->selected_bytes);
  label(d, B(REVIEWTITLE), "%s %u 份记录   %s",
        deleting ? "正在删除" : "确认删除", h->selected, size);
  for (unsigned k = 0; k < 4; k++) {
    const wm_file_t *f = h->files + k;
    if (h->selected == 1 && k == 0)
      label(d, rows[k], "");
    else if (h->selected == 1 && k == 1) {
      file_caption(h->files, name);
      label(d, rows[k], "#%03u   %s", h->files[0].id, name);
    } else if (h->selected == 1 && k == 2)
      label(d, rows[k], "%u 帧   %u 点   %s", h->files[0].frames,
            h->files[0].points, h->files[0].partial ? "未完成" : "已完成");
    else if (!f->id)
      label(d, rows[k], "");
    else {
      file_size_text(size, f->bytes);
      file_caption(f, name);
      label(d, rows[k], "#%03u   %s   %s", f->id, name, size);
    }
  }
  show(d, B(REVIEWARROWS), h->pages > 1 && !deleting);
  label(d, B(REVIEWPAGE), "第 %u / %u 页", h->page + 1, h->pages);
  label(d, B(REVIEWWARN), "%s",
        deleting ? "正在整理存储   请稍候"
                 : "包含全部工序和频谱   删除后无法恢复");
  show(d, B(REVIEWACTIONS), !deleting);
}
static bool manager_action(dashboard_t *d, const esp_gsp_event_t *e) {
  const wm_history_t *h = &d->hist;
  if (h->stage == H_TOOLS && gsp_dash_event_is_openmgr(e)) {
    if (!wm_history_recording() && h->disk != H_INDEXING)
      wm_manage(H_MANAGE, h->serial);
    return true;
  }
  if (h->stage < H_JOBS)
    return false;
  int cmd = H_NONE;
  if (h->stage == H_CONFIRM) {
    if (gsp_dash_event_is_reviewback(e) || gsp_dash_event_is_keepjobs(e))
      cmd = H_CANCEL;
    else if (gsp_dash_event_is_reviewprev(e))
      cmd = H_LIST_UP;
    else if (gsp_dash_event_is_reviewnext(e))
      cmd = H_LIST_DOWN;
    else if (gsp_dash_event_is_purgejobs(e))
      cmd = H_CONFIRM_DELETE;
  } else if (h->stage == H_JOBS) {
    if (gsp_dash_event_is_mgrback(e))
      cmd = h->multi ? H_MULTI : H_LIST_EXIT;
    else if (gsp_dash_event_is_mgrmulti(e))
      cmd = h->multi ? H_REVIEW : H_MULTI;
    else if (gsp_dash_event_is_mgrpage(e))
      cmd = H_MARK_PAGE;
    else if (gsp_dash_event_is_mgrolder(e))
      cmd = H_LIST_UP;
    else if (gsp_dash_event_is_mgrnewer(e))
      cmd = H_LIST_DOWN;
    else if (gsp_dash_event_is_job0(e))
      cmd = H_ROW0;
    else if (gsp_dash_event_is_job1(e))
      cmd = H_ROW1;
    else if (gsp_dash_event_is_job2(e))
      cmd = H_ROW2;
    else if (gsp_dash_event_is_job3(e))
      cmd = H_ROW3;
    else if (gsp_dash_event_is_trash0(e))
      cmd = H_DELETE0;
    else if (gsp_dash_event_is_trash1(e))
      cmd = H_DELETE1;
    else if (gsp_dash_event_is_trash2(e))
      cmd = H_DELETE2;
    else if (gsp_dash_event_is_trash3(e))
      cmd = H_DELETE3;
  }
  if (cmd != H_NONE)
    wm_manage(cmd, h->serial);
  return true;
}
