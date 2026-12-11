-- Legends of Norrath: the lon plugin's card window (Modern pack). Three tabs: Packs (the unopened packs and decks, each
-- with an Open button), Last opened (the newest delivery as a grid of cards with their pictures) and Collection (every
-- card owned, searched, filtered and sorted, as the same cells with how many are owned). A status line with Connect /
-- Disconnect sits above them. "/lon" or the EQ menu's Plugins > Legends of Norrath opens it.
--
-- The plugin owns the data (lon_view.h): this file only lays it out. It asks the plugin through hs.Plugin("lon"):
--   rev(open)        the view's revision, which moves only when what it shows changed
--   view()           the whole view, asked for only when rev moved
--   act(name, a, b)  open / again / connect / close / tab / filter / clear
--   cells(offset, count, pictures, anchor)   a window of the Collection's list (never the whole list)
-- A call to the plugin draws the window on the next HUD refresh too (the client cannot tell what the plugin's answer
-- depends on), so the window asks only when it has to: closed, only when ui.StateRevision moved (every command does,
-- /lon among them); open, at most every POLL seconds and when ui.StateRevision moved, and in between it is kept
-- (ui.RedrawIn). The pictures are files the plugin wrote into this folder's cache/ (hs.UI.assets.InterfaceImage); a
-- texture is asked for again on every draw, as the client wants, and only for the cards on screen, with at most
-- NEW_IMAGES_PER_DRAW first loads in one draw.
local API = hs.UI
local hud = dofile("lib/hud.lua")
local K = dofile("lib/dialogs_kit.lua")
local T = hud.T
local C = T.color

local PLUGIN = "lon"
local WINDOW = "LonCardWnd"
local TITLE = "Legends of Norrath"
local POLL = 0.25               -- seconds between asks while the window is up
local NEW_IMAGES_PER_DRAW = 3   -- pictures loaded for the first time in one draw (each is a file read and a decode)
local MAX_LOADED_KEYS = 512     -- the table of pictures already loaded starts afresh past this
-- The grid's numbers are the plugin's (view.grid, lon_view.h GridNumbers), taken when a view arrives; these are the
-- fallbacks until then or when a field is missing or unusable.
local FALLBACK_COLUMNS, FALLBACK_MARGIN_ROWS, FALLBACK_WINDOW_CELLS, FALLBACK_VISIBLE_ROWS = 5, 1, 60, 9
local columns = FALLBACK_COLUMNS
local GAP = 7                   -- design pixels between cards
local FRAME = 3                 -- the rarity border's width
local NAME_H, RARITY_H = 15, 13 -- the two text lines under the picture
local SCROLLBAR = 16            -- room kept for the grid's scroll bar when it scrolls
-- The window: resizable from its edges and corner (lib/hud.lua hud.Dialog opts.resizable, its size kept as
-- hud.size.<window>); these are its first size and its smallest, in design pixels. The grids and the packs list
-- take the height there is.
local WINDOW_W, WINDOW_H = 640, 720
local MIN_W, MIN_H = 520, 420
local MIN_GRID_ROWS = 1
local HOVER_RING = 2            -- the hover outline's width, outside the rarity frame (design pixels)

-- The rarity frames, all in one place (as the approved mockup: a dark grey near the card's body for common, a
-- bright silver for uncommon, gold for rare; the rest of the window follows the palette). Foil: a bright gradient
-- of its own. Any other rarity (Promo, Fixed, Raid, Ultra Rare, the EQ ones, unnamed) and a product: a mid grey,
-- apart from both common and uncommon.
local BORDER = {
  common = { 0.165, 0.176, 0.204, 1 },
  uncommon = { 0.835, 0.859, 0.890, 1 },
  rare = { 0.788, 0.635, 0.227, 1 },
  other = { 0.420, 0.435, 0.470, 1 },
}
local FOIL_TOP = { 0.435, 0.827, 1.000, 1 }
local FOIL_BOTTOM = { 1.000, 0.827, 0.435, 1 }
local TAG_BG = { 0, 0, 0, 0.66 }

local plugin = nil       -- hs.Plugin(PLUGIN), looked up on the first ask
local shown = false
local view = nil         -- the plugin's view (its tables are this file's own; per-view labels are added to them)
local rev = nil
local seenOpen = 0       -- the open_serial last acted on
local seenTab = nil      -- the tab_serial last acted on
local selectTab = nil    -- a tab to select on the next draw (the plugin chose it)
local activeTab = nil    -- the tab shown, as the plugin was last told
local lastStateRev = nil
local nextPoll = 0
local loaded, loadedCount = {}, 0 -- pictures whose first load was done
local packsLabel = "Packs###packs"
local moreLabel, againTip = nil, nil
local showNotice = false
local fitWidth, fitRev = nil, nil -- the card width the names were cut for

-- The Collection tab. Lua never holds the whole list: it asks cells(offset, count, pictures, anchor) for the rows on
-- screen and one row either side (at most maxWindowCells a call), again only when the range moves past what it
-- has, the list was built again, or a picture it has is still being written.
local marginRows = FALLBACK_MARGIN_ROWS -- a row either side of the ones on screen
-- At most maxWindowCells cells come in one cells() answer, so the Collection grid is at most maxVisibleRows whole rows
-- high: any scroll then shows at most one row more, and those with the two margins fit one answer (lon_view.h).
local maxWindowCells = FALLBACK_WINDOW_CELLS
local maxVisibleRows = FALLBACK_VISIBLE_ROWS
local SCROLL_IDLE_RETRY = 0.1 -- seconds: pictures load once the grid stops scrolling
local collectionLabel = "Collection###collection"
local setItems = { { 0, "All sets" } }
local col = nil               -- the last cells() answer: rev, total, offset, cells
local colByIndex = {}         -- its cells by place in the list (0-based), filled when an answer arrives
local colAskFrom, colAskTo = 0, -1 -- the places last asked for
local colPending = false      -- a picture in it is still being written
local colNextAsk = 0
local colRefetch = false
local colFitWidth = nil
local anchor = nil            -- the first card on screen, to stay at after the list is built again
local ANCHOR_HOLD = 1         -- seconds after a filter change in which the grid does not follow its old top card
local SEARCH_MAX_BYTES = 64   -- the search field's length: lon_view.h kMaxSearchBytes, which the plugin keeps
-- The controls' widths (design pixels); the search box takes what is left of the row.
local KIND_W, RARITY_W, SET_W, SORT_W = 150, 140, 130, 170
local SEARCH_MIN_W = 180
local CHECKBOX_W = 30         -- the check box and its gap, beside its label
local CONTROL_GAP = 8
local FOIL_LABEL = "Foil only"
local FOIL_ID = FOIL_LABEL .. "##lon"
local lastTop = nil
local searchText = nil        -- the search field's text (from the plugin's filter at first)
local KIND_ITEMS = { { "all", "All kinds" }, { "cards", "Cards" }, { "loot", "Loot" }, { "products", "Packs and decks" } }
local RARITY_ITEMS = { { "all", "All rarities" }, { "common", "Common" }, { "uncommon", "Uncommon" }, { "rare", "Rare" },
  { "ultra_rare", "Ultra Rare" }, { "promo", "Promo" }, { "fixed", "Fixed" }, { "raid", "Raid" },
  { "other", "Other" } }
local SORT_ITEMS = { { "set", "By set and number" }, { "name", "By name" }, { "rarity", "By rarity" },
  { "count", "By count" } }

-- A whole number of at least `low` from the plugin, else the fallback.
local function count(x, low, fallback)
  if math.type(x) == "integer" and x >= low then return x end
  return fallback
end

-- The plugin's grid numbers. The visible rows are also worked out from the other three and the smaller kept, so a
-- mismatch can only make the grid shorter, never the ask larger than one answer.
local function takeGrid(g)
  g = type(g) == "table" and g or {}
  columns = count(g.columns, 1, FALLBACK_COLUMNS)
  marginRows = count(g.margin_rows, 0, FALLBACK_MARGIN_ROWS)
  maxWindowCells = count(g.max_window_cells, columns, FALLBACK_WINDOW_CELLS)
  local derived = maxWindowCells // columns - 1 - 2 * marginRows
  maxVisibleRows = math.max(1, math.min(count(g.max_visible_rows, 1, FALLBACK_VISIBLE_ROWS), derived))
end

local function ask(open)
  plugin = plugin or hs.Plugin(PLUGIN)
  if not plugin then return end
  local r = plugin.rev(open)
  if r == nil or r == rev then return end
  local v = plugin.view()
  if type(v) ~= "table" then return end
  rev = r
  view = v
  -- what is worked out once per view, not per draw
  if (v.open_serial or 0) > seenOpen then
    seenOpen = v.open_serial
    shown = true
  end
  if v.tab_serial ~= seenTab then
    seenTab = v.tab_serial
    selectTab = v.tab
    activeTab = v.tab
  end
  takeGrid(v.grid)
  packsLabel = "Packs (" .. #v.packs .. ")###packs"
  for _, row in ipairs(v.packs) do
    row.countLabel = "x" .. row.count
    row.openId = "Open##" .. row.id
  end
  for _, c in ipairs(v.cards) do
    local tags = c.foil and "  [foil]" or (c.loot and "  [loot]" or "")
    c.tip = c.rarity ~= "" and (c.name .. "\n" .. c.rarity .. tags) or (c.name .. tags)
    c.fit = nil
  end
  moreLabel = (v.more or 0) > 0 and ("... and " .. v.more .. " more") or nil
  againTip = v.can_open_another and ("Open one more " .. v.another_name) or nil
  showNotice = v.notice ~= "" and v.notice ~= v.status
  collectionLabel = "Collection (" .. (v.owned_kinds or 0) .. ")###collection"
  setItems = { { 0, "All sets" } }
  for _, set in ipairs(v.sets or {}) do setItems[#setItems + 1] = { set, "Set " .. set } end
  if searchText == nil and v.filter then searchText = v.filter.search end
end

local function act(name, a, b)
  plugin = plugin or hs.Plugin(PLUGIN)
  if plugin then plugin.act(name, a, b) end
  nextPoll = 0 -- what it did shows on the next draw
end

local function colored(c, text) ui.TextColored(c[1], c[2], c[3], 1, text) end

local function statusColor(kind)
  if kind == "failed" or kind == "unusable" then return C.danger end
  if kind == "ready" then return C.good end
  if kind == "connecting" or kind == "syncing" then return C.muted end
  return C.text
end

-- A picture's texture, or nil (not yet loaded in this draw's allowance, or no such file). Asked for on every draw.
local function picture(path, budget)
  if path == "" or not (API.assets and API.assets.InterfaceImage) then return nil, budget end
  if not loaded[path] then
    if budget <= 0 then return nil, budget end
    budget = budget - 1
    if loadedCount >= MAX_LOADED_KEYS then loaded, loadedCount = {}, 0 end
    loaded[path] = true
    loadedCount = loadedCount + 1
  end
  local tex = API.assets.InterfaceImage(path)
  return tex, budget
end

-- One card: the rarity border, the picture (or a plain placeholder), the tag, the name cut to fit and the rarity.
local function drawCard(c, x0, y0, cw, ch, s, budget)
  local x1, y1 = x0 + cw, y0 + ch
  local r5, r3 = 5 * s, 3 * s
  local f = FRAME * s
  if c.border == "foil" then
    ui.DrawRectGradient(x0, y0, x1, y1, FOIL_TOP[1], FOIL_TOP[2], FOIL_TOP[3], 1,
      FOIL_BOTTOM[1], FOIL_BOTTOM[2], FOIL_BOTTOM[3], 1)
  else
    local b = BORDER[c.border] or BORDER.other
    ui.DrawRectFilled(x0, y0, x1, y1, b[1], b[2], b[3], 1, r5)
  end
  -- hovered: an outline outside the frame, so the rarity colour stays visible
  local hovered = ui.IsMouseHoveringRect(x0, y0, x1, y1) and ui.IsWindowHovered()
  if hovered then
    local ring = HOVER_RING * s
    local a = C.accent
    ui.DrawRect(x0 - ring, y0 - ring, x1 + ring, y1 + ring, a[1], a[2], a[3], 1, r5 + ring, ring)
  end
  -- the card's body in the palette's own colour, so its text reads the same on every rarity
  local wc = C.window
  ui.DrawRectFilled(x0 + f, y0 + f, x1 - f, y1 - f, wc[1], wc[2], wc[3], 1, r3)
  local ax0, ay0 = x0 + f, y0 + f
  local side = cw - 2 * f
  local ax1, ay1 = ax0 + side, ay0 + side
  local tex
  tex, budget = picture(c.art, budget)
  if tex then
    ui.DrawImage(tex, ax0, ay0, ax1, ay1, 0, 0, 1, 1, 1, 1, 1, 1)
  else
    local inset = C.inset
    ui.DrawRectFilled(ax0, ay0, ax1, ay1, inset[1], inset[2], inset[3], 0.9, r3)
    if c.pending or (c.art ~= "" and budget <= 0) then
      T.Text((ax0 + ax1) / 2, (ay0 + ay1) / 2 - 7 * s, "...", C.faint, T.font.small, "center")
    end
  end
  if c.foil or c.loot then
    local label = c.loot and "LOOT" or "FOIL"
    local tw, th = T.TextSize(label, T.font.tiny)
    local tx1, ty0 = ax1 - 3 * s, ay0 + 3 * s
    ui.DrawRectFilled(tx1 - tw - 6 * s, ty0, tx1, ty0 + th + 2 * s, TAG_BG[1], TAG_BG[2], TAG_BG[3], TAG_BG[4], 2 * s)
    T.Text(tx1 - tw - 3 * s, ty0 + 1 * s, label, C.gold, T.font.tiny)
  end
  if c.count and c.count ~= "" then -- how many are owned (the Collection tab), at the picture's foot
    local tw, th = T.TextSize(c.count, T.font.small)
    local tx1, ty1 = ax1 - 3 * s, ay1 - 3 * s
    ui.DrawRectFilled(tx1 - tw - 6 * s, ty1 - th - 2 * s, tx1, ty1, TAG_BG[1], TAG_BG[2], TAG_BG[3], TAG_BG[4], 2 * s)
    T.Text(tx1 - tw - 3 * s, ty1 - th - 1 * s, c.count, C.text, T.font.small)
  end
  if not c.fit then c.fit = T.Fit(c.name, side - 4 * s, T.font.small) end
  T.Text(ax0 + 2 * s, ay1 + 2 * s, c.fit, C.text, T.font.small)
  if c.rarity ~= "" then T.Text(ax0 + 2 * s, ay1 + (2 + NAME_H) * s, c.rarity, C.muted, T.font.tiny) end
  if hovered then ui.SetTooltip(c.tip) end
  return budget
end

-- A card's width and height when the cards share `inner` pixels of width.
local function cardSize(inner, s)
  local cw = math.floor((inner - (columns - 1) * GAP * s) / columns)
  return cw, cw + (NAME_H + RARITY_H + 4) * s
end

-- Whole rows that fit `room` with cards `ch` high, at least MIN_GRID_ROWS, at most maxRows (nil: no bound).
local function rowsFitting(room, ch, s, maxRows)
  local gap = GAP * s
  local fit = math.max(MIN_GRID_ROWS, math.floor((room + gap) / (ch + gap)))
  if maxRows then fit = math.min(fit, maxRows) end
  return fit
end

-- The card size and the grid's height for `rows` rows in w x availH. The cards sit HOVER_RING inside the grid, so
-- a hovered card's outline is not cut by the grid's clip; they are narrower beside a scroll bar when not every row
-- fits. A scrolling grid fills the height there is, its last row shown in part, but is never taller than maxRows
-- whole rows (nil: no bound); past that the space under it stays empty.
local function gridLayout(w, availH, rows, s, maxRows)
  local gap = GAP * s
  local pad = 2 * HOVER_RING * s
  local room = availH - pad
  local cw, ch = cardSize(w - pad, s)
  local fit = rowsFitting(room, ch, s, maxRows)
  local scrolls = rows > fit
  if scrolls then
    cw, ch = cardSize(w - pad - SCROLLBAR * s, s)
    fit = rowsFitting(room, ch, s, maxRows)
  end
  local shownRows = math.min(rows, fit)
  local gridH = shownRows * ch + math.max(shownRows - 1, 0) * gap
  if scrolls then
    local capH = maxRows and (maxRows * ch + (maxRows - 1) * gap)
    gridH = math.max(gridH, capH and math.min(room, capH) or room)
  end
  return cw, ch, gridH + pad
end

local function drawGrid(v, w, availH, s)
  local n = #v.cards
  local rows = (n + columns - 1) // columns
  local gap = GAP * s
  -- (no row bound: the view holds all of its at most 60 cards, so a tall grid asks the plugin for nothing more)
  local cw, ch, gridH = gridLayout(w, availH, rows, s)
  if fitWidth ~= cw or fitRev ~= rev then
    for _, c in ipairs(v.cards) do c.fit = nil end
    fitWidth, fitRev = cw, rev
  end
  if not ui.BeginChild("##longrid", w, gridH, false) then
    ui.EndChild()
    return
  end
  local inset = HOVER_RING * s
  local cx, cy = ui.GetCursorScreenPos() -- (already moved by the scroll)
  local top = ui.GetScrollY()
  local first = math.max(0, math.floor(top / (ch + gap)))
  local last = math.min(rows - 1, math.floor((top + gridH) / (ch + gap)))
  local budget = NEW_IMAGES_PER_DRAW
  for row = first, last do
    for col = 0, columns - 1 do
      local i = row * columns + col + 1
      local c = v.cards[i]
      if c then
        budget = drawCard(c, cx + inset + col * (cw + gap), cy + inset + row * (ch + gap), cw, ch, s, budget)
      end
    end
  end
  -- the whole grid's height, for the scroll range
  ui.SetCursorScreenPos(cx, cy)
  ui.Dummy(columns * cw + (columns - 1) * gap + 2 * inset, rows * ch + math.max(rows - 1, 0) * gap + 2 * inset)
  ui.EndChild()
  if budget <= 0 then ui.RedrawIn(0) end -- the rest load on the next draws
end

local function drawLast(v, x, w, s)
  if not v.has_delivery then
    colored(C.muted, "Nothing opened yet. Open a pack or deck on the Packs tab.")
    return
  end
  colored(C.muted, v.source)
  ui.Dummy(0, 2 * s)
  -- the grid takes the height left above the footer (the "more" line, the buttons)
  local _, lineH = ui.CalcTextSize("Ag")
  local _, availH = ui.GetContentRegionAvail()
  drawGrid(v, w, availH - K.FooterH(s) - (moreLabel and lineH or 0) - 8 * s, s)
  if moreLabel then colored(C.faint, moreLabel) end
  ui.Dummy(0, 4 * s)
  local bh = K.ButtonH(s)
  if v.can_open_another then
    if ui.Button("Open another##lon", 120 * s, bh) then act("again") end
    if againTip and ui.IsItemHovered() then ui.SetTooltip(againTip) end
    ui.SameLine()
  end
  if ui.Button("To packs##lon", 100 * s, bh) then
    selectTab = "packs"
  end
  if v.summary ~= "" then
    local tw = ui.CalcTextSize(v.summary)
    local wx = ui.GetWindowPos()
    ui.SameLine(x - wx + w - tw)
    colored(C.muted, v.summary)
  end
end

local function drawPacks(v, s)
  local n = #v.packs
  if n == 0 then
    colored(C.muted, v.status_kind == "ready" and "No unopened packs or decks."
      or "Your packs and decks show here once the collection has come in.")
    return
  end
  local rowH = K.ButtonH(s)
  local flags = ui.TableFlags.RowBg | ui.TableFlags.SizingStretchProp
  local _, availH = ui.GetContentRegionAvail()
  local full = n * (rowH + 4 * s)
  if full > availH then flags = flags | ui.TableFlags.ScrollY end
  local height = math.max(rowH, math.min(full, availH))
  if ui.BeginTable("##lonpacks", 3, flags, 0, height) then
    ui.TableSetupColumn("Name", ui.TableColumnFlags.WidthStretch, 1.0)
    ui.TableSetupColumn("Count", ui.TableColumnFlags.WidthFixed, 50 * s)
    ui.TableSetupColumn("##open", ui.TableColumnFlags.WidthFixed, 70 * s)
    local busy = v.status_kind ~= "ready"
    for i, row in ipairs(v.packs) do
      ui.TableNextRow()
      ui.TableNextColumn()
      colored(C.text, row.name)
      if ui.IsItemHovered() then ui.SetTooltip(row.kind) end
      ui.TableNextColumn()
      colored(C.muted, row.countLabel)
      ui.TableNextColumn()
      ui.BeginDisabled(busy)
      if ui.SmallButton(row.openId) then act("open", i, row.id) end
      ui.EndDisabled()
    end
    ui.EndTable()
  end
end

-- The Collection tab --------------------------------------------------------------------------------------------

local topPending = false  -- scroll to the top on the next grid draw (a filter changed)
local noAnchorUntil = 0   -- after a filter change the grid starts at the top, not at the card it showed

local function filterChanged()
  topPending = true
  noAnchorUntil = ui.Clock() + ANCHOR_HOLD
  anchor = nil
end

-- One answer of cells(): kept by place, the old one dropped. Returns whether the list was built again since the last
-- answer, and where the anchor card is now (-1: not in the list).
local function askCells(offset, count)
  plugin = plugin or hs.Plugin(PLUGIN)
  if not plugin then return false, -1 end
  local r = plugin.cells(offset, count, true, anchor or 0)
  if type(r) ~= "table" or type(r.cells) ~= "table" then return false, -1 end
  local rebuilt = col == nil or col.rev ~= r.rev
  col = r
  for k in pairs(colByIndex) do colByIndex[k] = nil end
  colPending = false
  for _, c in ipairs(r.cells) do
    colByIndex[c.index] = c
    if c.pending then colPending = true end
  end
  colFitWidth = nil
  return rebuilt, r.anchor or -1
end

local function combo(id, width, items, current, key)
  local label = items[1][2]
  for i = 1, #items do
    if items[i][1] == current then label = items[i][2] end
  end
  ui.SetNextItemWidth(width)
  if ui.BeginCombo(id, label) then
    for i = 1, #items do
      local it = items[i]
      if ui.Selectable(it[2], it[1] == current) and it[1] ~= current then
        act("filter", key, it[1])
        filterChanged()
      end
    end
    ui.EndCombo()
  end
end

local function drawCollectionGrid(v, w, s)
  local total = v.collection_shown or 0
  if col and col.rev == v.collection_revision then total = col.total end
  local rows = (total + columns - 1) // columns
  local gap = GAP * s
  local _, availH = ui.GetContentRegionAvail()
  local cw, ch, gridH = gridLayout(w, availH, rows, s, maxVisibleRows)
  local step = ch + gap
  local pad = HOVER_RING * s
  if not ui.BeginChild("##loncollection", w, gridH, false) then
    ui.EndChild()
    return
  end
  local now = ui.Clock()
  if topPending then
    ui.SetScrollY(0)
    topPending = false
  end
  local cx, cy = ui.GetCursorScreenPos() -- (already moved by the scroll)
  local top = ui.GetScrollY()
  local first = math.max(0, math.floor(top / step))
  local last = math.min(rows - 1, math.floor((top + gridH) / step))
  -- the cells on screen and a row either side; never more than one answer holds (maxVisibleRows already keeps
  -- it so; this is the second guard)
  local from = math.max(0, first - marginRows) * columns
  local to = math.min(total, (last + 1 + marginRows) * columns, from + maxWindowCells) - 1
  -- asked again only when the range moves past what was asked (not past what came: a short answer is accepted)
  if col == nil or col.rev ~= v.collection_revision or colRefetch or from < colAskFrom or to > colAskTo
      or (colPending and now >= colNextAsk) then
    colAskFrom, colAskTo = from, to
    local rebuilt, at = askCells(from, math.max(to - from + 1, 0))
    colRefetch = false
    colNextAsk = now + POLL
    -- built again (a delivery, a removal): stay at the card that was at the top
    if rebuilt and anchor and at >= 0 and now >= noAnchorUntil then
      local want = (at // columns) * step
      if math.abs(want - top) >= 1 then
        ui.SetScrollY(want)
        colRefetch = true -- the cells for that place, on the next draw
      end
    end
    if rebuilt then noAnchorUntil = 0 end
  end
  if colPending then ui.RedrawIn(math.max(0, colNextAsk - now)) end
  -- pictures load only while the grid stands still
  local scrolling = lastTop ~= nil and top ~= lastTop
  lastTop = top
  local budget = scrolling and 0 or NEW_IMAGES_PER_DRAW
  if colFitWidth ~= cw then
    for _, c in pairs(colByIndex) do c.fit = nil end
    colFitWidth = cw
  end
  local firstCell = nil
  local inset = C.inset
  for row = first, last do
    for k = 0, columns - 1 do
      local i = row * columns + k
      if i < total then
        local x0, y0 = cx + pad + k * (cw + gap), cy + pad + row * step
        local c = colByIndex[i]
        if c then
          budget = drawCard(c, x0, y0, cw, ch, s, budget)
          if not firstCell then firstCell = c end
        else
          ui.DrawRectFilled(x0, y0, x0 + cw, y0 + ch, inset[1], inset[2], inset[3], 0.6, 5 * s)
        end
      end
    end
  end
  if firstCell and now >= noAnchorUntil then anchor = firstCell.id end
  ui.SetCursorScreenPos(cx, cy)
  ui.Dummy(columns * cw + (columns - 1) * gap + 2 * pad, rows * ch + math.max(rows - 1, 0) * gap + 2 * pad)
  ui.EndChild()
  if budget <= 0 then ui.RedrawIn(scrolling and SCROLL_IDLE_RETRY or 0) end
end

local function drawCollection(v, w, s)
  -- the whole collection is there once the session is ready, card data or not
  if not v.collection_ready then
    colored(C.muted, v.status_kind == "idle" and "Not connected: your cards show here once you connect." or v.status)
    return
  end
  if v.names_missing then
    colored(C.faint, "Names and pictures need your Legends of Norrath folder: /lon set client_dir <path>")
  end
  if (v.owned_kinds or 0) == 0 then
    colored(C.muted, "Your collection is empty.")
    return
  end
  local f = v.filter
  -- One row when the window is wide enough, else two; either way the search box stretches so that the first row
  -- ends at the grid's right edge.
  local sp = CONTROL_GAP * s
  local foilW = ui.CalcTextSize(FOIL_LABEL) + CHECKBOX_W * s
  local rest = (KIND_W + RARITY_W + SET_W + SORT_W) * s + foilW + 5 * sp
  local oneRow = w >= SEARCH_MIN_W * s + rest
  local searchW = oneRow and (w - rest) or (w - (KIND_W + RARITY_W) * s - 2 * sp)
  ui.SetNextItemWidth(math.max(searchW, SEARCH_MIN_W * s))
  local text = ui.InputTextWithHint("##lonsearch", "Find a card", searchText or "", SEARCH_MAX_BYTES)
  if text ~= searchText then
    searchText = text
    act("filter", "search", text)
    filterChanged()
  end
  ui.SameLine(0, sp)
  combo("##lonkind", KIND_W * s, KIND_ITEMS, f.kind, "kind")
  ui.SameLine(0, sp)
  combo("##lonrarity", RARITY_W * s, RARITY_ITEMS, f.rarity, "rarity")
  if oneRow then ui.SameLine(0, sp) end
  combo("##lonset", SET_W * s, setItems, f.set, "set")
  ui.SameLine(0, sp)
  combo("##lonsort", SORT_W * s, SORT_ITEMS, f.sort, "sort")
  ui.SameLine(0, sp)
  local on, changed = ui.Checkbox(FOIL_ID, f.foil)
  if changed then
    act("filter", "foil", on)
    filterChanged()
  end
  colored(C.muted, v.collection_header)
  ui.Dummy(0, 2 * s)
  if (v.collection_shown or 0) == 0 then
    -- nothing shown and no filter narrowing it: the list is not built yet (just after switching to the tab)
    if (v.collection_revision or 0) == 0 or not f.narrows then
      colored(C.faint, "Sorting your collection...")
      return
    end
    colored(C.muted, "No card matches.")
    if f.narrows and ui.Button("Clear filters##lon", 120 * s, K.ButtonH(s)) then
      act("clear")
      searchText = ""
      filterChanged()
    end
    return
  end
  drawCollectionGrid(v, w, s)
end

local function body(x, y, w, h, s)
  local v = view
  local wx = ui.GetWindowPos()
  -- the status line, with Connect or Disconnect at its right
  local bw = 100 * s
  local button = v.can_connect and "Connect##lon" or (v.can_close and "Disconnect##lon" or nil)
  ui.PushTextWrapPos(x - wx + w - (button and bw + 8 * s or 0))
  colored(statusColor(v.status_kind), v.status)
  ui.PopTextWrapPos()
  if button then
    ui.SameLine(x - wx + w - bw)
    if ui.Button(button, bw, K.ButtonH(s)) then act(v.can_connect and "connect" or "close") end
  end
  if showNotice then
    ui.PushTextWrapPos(x - wx + w)
    colored(C.faint, v.notice)
    ui.PopTextWrapPos()
  end
  ui.Dummy(0, 2 * s)

  local current = nil
  if ui.BeginTabBar("##lontabs") then
    local sel = ui.TabItemFlags.SetSelected
    if ui.BeginTabItem(packsLabel, selectTab == "packs" and sel or 0) then
      current = "packs"
      ui.EndTabItem()
    end
    if ui.BeginTabItem("Last opened###last", selectTab == "last" and sel or 0) then
      current = "last"
      ui.EndTabItem()
    end
    if ui.BeginTabItem(collectionLabel, selectTab == "collection" and sel or 0) then
      current = "collection"
      ui.EndTabItem()
    end
    ui.EndTabBar()
  end
  selectTab = nil
  if current and current ~= activeTab then
    activeTab = current
    act("tab", current)
  end
  ui.Dummy(0, 2 * s)
  if current == "last" then drawLast(v, x, w, s)
  elseif current == "collection" then drawCollection(v, w, s)
  else drawPacks(v, s) end
end

local OPTS = {
  keepTitle = true,
  size = function() return WINDOW_W, WINDOW_H end, -- the first size; the player's is kept (hud.size.LonCardWnd)
  resizable = { MIN_W, MIN_H },
  place = function(W, H, w, h) return K.Centered(W, H, w, h) end,
  onClose = function() shown = false end,
}

ui.window(TITLE, function()
  if not API.session.InGame() then return end
  local stateRev = ui.StateRevision()
  if not shown then
    -- closed: ask only after a command or another action (a /lon among them)
    if stateRev ~= lastStateRev then
      lastStateRev = stateRev
      ask(false)
      nextPoll = 0
    end
    if not shown then return end
  else
    local now = ui.Clock()
    if stateRev ~= lastStateRev or now >= nextPoll then
      lastStateRev = stateRev
      nextPoll = now + POLL
      ask(true)
    end
    ui.RedrawIn(math.max(0, nextPoll - now))
  end
  OPTS.shown = shown and view ~= nil
  hud.Dialog(WINDOW, TITLE, OPTS, body)
end)
