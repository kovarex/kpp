// imgui's differential harness (docs/path-to-factorio.md, "imgui converts"): built once with the C++ library and
// once converted with it, it must print the same bytes. The game draws its debug windows with dear imgui 1.53
// (DebugTools, ImguiSDL), so the harness drives imgui headless as the game does, through its whole interface:
// - font atlases: the default font and each font of the list (the game's data/core/fonts), built at several sizes,
//   oversamplings and glyph ranges, merged, with custom rectangles, packed by stb_rect_pack and rasterized by the
//   stb_truetype written into imgui_draw.cpp: the textures' hashes, each font's metrics and glyphs, and text
//   measured and wrapped with each;
// - frames of a window of the harness, each widget's rectangle recorded and clicked, dragged, typed into and
//   scrolled by a script of inputs: buttons, checkboxes, text inputs (stb_textedit's editing, selection, undo,
//   the clipboard, callbacks), sliders, drags, color editors and pickers, combos, lists, trees, menus, popups,
//   modals, tooltips, child windows, columns, the list clipper, drag and drop, logging, filters, fonts and
//   styles, and a canvas drawn with the draw list's every primitive;
// - frames of imgui's demo window with every header and tree node of two levels open, the style editor and the
//   metrics window, and a seeded monkey clicking, dragging, scrolling and typing into the demo and the style
//   editor;
// - the settings: written to an .ini file at shutdown and read by a context of its own.
// Each frame prints a hash of its draw data (vertices, indices, commands), its counts and imgui's outputs.
//
//   imgui LISTFILE > output.txt (harness.cmd imgui builds and compares both)
#include <imgui/imgui.h>
#include <imgui/imgui_internal.h>
#include <float.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint64_t randomState = 0x9E3779B97F4A7C15ull;

static uint32_t nextRandom()
{
  randomState ^= randomState << 13;
  randomState ^= randomState >> 7;
  randomState ^= randomState << 17;
  return (uint32_t)(randomState >> 32);
}

// A number below n (0 when n is 0).
static uint32_t below(uint32_t n)
{
  return n == 0 ? 0 : nextRandom() % n;
}

static const uint64_t hashStart = 14695981039346656037ull;

static uint64_t hashBytes(uint64_t hash, const void* data, size_t size)
{
  const unsigned char* bytes = (const unsigned char*)data;
  for (size_t i = 0; i < size; ++i)
  {
    hash ^= bytes[i];
    hash *= 1099511628211ull;
  }
  return hash;
}

static uint64_t hashU32(uint64_t hash, uint32_t value)
{
  return hashBytes(hash, &value, sizeof(value));
}

static uint64_t hashFloat(uint64_t hash, float value)
{
  return hashBytes(hash, &value, sizeof(value));
}

// The fonts of the list, by their paths.
static char fontPaths[64][1024];
static int fontCount = 0;

static void readList(const char* listPath)
{
  FILE* file = fopen(listPath, "rb");
  if (!file)
  {
    printf("cannot read %s\n", listPath);
    return;
  }
  char line[1024];
  while (fgets(line, sizeof(line), file) && fontCount < 64)
  {
    size_t length = strlen(line);
    while (length > 0 && (line[length - 1] == '\n' || line[length - 1] == '\r' || line[length - 1] == ' '))
      line[--length] = 0;
    if (length > 4 && strcmp(line + length - 4, ".ttf") == 0)
      strcpy(fontPaths[fontCount++], line);
  }
  fclose(file);
  printf("%d fonts in the list\n", fontCount);
}

// The file name of a path.
static const char* baseName(const char* path)
{
  const char* name = path;
  for (const char* c = path; *c; ++c)
    if (*c == '/' || *c == '\\')
      name = c + 1;
  return name;
}

// The font of the list whose file name is name, or null.
static const char* fontNamed(const char* name)
{
  for (int i = 0; i < fontCount; ++i)
    if (strcmp(baseName(fontPaths[i]), name) == 0)
      return fontPaths[i];
  return NULL;
}

static const char* sampleTexts[] = {
  "The quick brown fox jumps over the lazy dog",
  "Hello, world! 0123456789 (){}[]<>",
  "A line\nand another one\n\nafter an empty one",
  "Wrapping: a long sentence with many words that does not fit on one line of a narrow window at all",
  "Tabs\tand    spaces, punctuation: ;:,.!?",
  "\xc3\x89t\xc3\xa9 \xc3\xa0 Z\xc3\xbcrich, \xc5\x81\xc3\xb3" "d\xc5\xba",
  "\xd0\x9f\xd1\x80\xd0\xb8\xd0\xb2\xd0\xb5\xd1\x82, \xd0\xbc\xd0\xb8\xd1\x80",
  "\xe3\x81\x93\xe3\x82\x93\xe3\x81\xab\xe3\x81\xa1\xe3\x81\xaf\xe4\xb8\x96\xe7\x95\x8c",
};

// An atlas built, its texture as both formats, and each of its fonts: metrics, glyphs, and the sample texts
// measured and wrapped with it.
static void reportAtlas(const char* name, ImFontAtlas* atlas)
{
  unsigned char* pixels = NULL;
  int width = 0, height = 0, bytesPerPixel = 0;
  atlas->GetTexDataAsAlpha8(&pixels, &width, &height, &bytesPerPixel);
  uint64_t alpha = hashBytes(hashStart, pixels, (size_t)width * height * bytesPerPixel);
  int coverage = 0;
  for (int i = 0; i < width * height; ++i)
    coverage += pixels[i] != 0;
  atlas->GetTexDataAsRGBA32(&pixels, &width, &height, &bytesPerPixel);
  uint64_t rgba = hashBytes(hashStart, pixels, (size_t)width * height * bytesPerPixel);
  printf("atlas %s: %dx%d, alpha8 %016llx (%d pixels set), rgba32 %016llx, %d fonts, %d custom rects, white uv %.9g %.9g\n", name,
         width, height, (unsigned long long)alpha, coverage, (unsigned long long)rgba, atlas->Fonts.Size, atlas->CustomRects.Size,
         atlas->TexUvWhitePixel.x, atlas->TexUvWhitePixel.y);
  for (int r = 0; r < atlas->CustomRects.Size; ++r)
  {
    const ImFontAtlas::CustomRect& rect = atlas->CustomRects[r];
    printf("  rect %d: id %u, %ux%u at %u,%u, advance %.9g\n", r, rect.ID, rect.Width, rect.Height, rect.X, rect.Y, rect.GlyphAdvanceX);
  }
  for (int f = 0; f < atlas->Fonts.Size; ++f)
  {
    ImFont* font = atlas->Fonts[f];
    uint64_t glyphs = hashStart;
    for (int g = 0; g < font->Glyphs.Size; ++g)
    {
      const ImFontGlyph& glyph = font->Glyphs[g];
      glyphs = hashU32(glyphs, glyph.Codepoint);
      glyphs = hashFloat(glyphs, glyph.AdvanceX);
      glyphs = hashFloat(hashFloat(hashFloat(hashFloat(glyphs, glyph.X0), glyph.Y0), glyph.X1), glyph.Y1);
      glyphs = hashFloat(hashFloat(hashFloat(hashFloat(glyphs, glyph.U0), glyph.V0), glyph.U1), glyph.V1);
    }
    glyphs = hashBytes(glyphs, font->IndexAdvanceX.Data, font->IndexAdvanceX.Size * sizeof(float));
    glyphs = hashBytes(glyphs, font->IndexLookup.Data, font->IndexLookup.Size * sizeof(unsigned short));
    // (the name at most 31 characters, sizeof(ImFontConfig::Name) - 1: AddFontFromFileTTF writes it with snprintf, which
    // imgui_draw.cpp makes MSVC's _snprintf, leaving one it cut short unterminated, "NotoSansArabic-SemiBold.ttf, 13px"
    // among them; the conversion's every platform has C's snprintf, overrides/source-edits.txt)
    printf("  font %d (%.31s): size %.9g, ascent %.9g, descent %.9g, %d glyphs %016llx, fallback %u advance %.9g, display offset %.9g %.9g\n", f,
           font->GetDebugName(), font->FontSize, font->Ascent, font->Descent, font->Glyphs.Size, (unsigned long long)glyphs,
           font->FallbackChar, font->FallbackAdvanceX, font->DisplayOffset.x, font->DisplayOffset.y);
    for (int t = 0; t < (int)(sizeof(sampleTexts) / sizeof(sampleTexts[0])); ++t)
    {
      const char* text = sampleTexts[t];
      const char* end = text + strlen(text);
      const char* remaining = NULL;
      ImVec2 size = font->CalcTextSizeA(font->FontSize, FLT_MAX, 0.0f, text, end, &remaining);
      ImVec2 wrapped = font->CalcTextSizeA(font->FontSize * 1.5f, FLT_MAX, 120.0f, text, end, NULL);
      ImVec2 cut = font->CalcTextSizeA(font->FontSize, 90.0f, 0.0f, text, end, &remaining);
      const char* wrapAt = font->CalcWordWrapPositionA(1.0f, text, end, 150.0f);
      printf("    text %d: %.9g x %.9g, wrapped %.9g x %.9g, cut %.9g x %.9g at %d, wraps at %d\n", t, size.x, size.y, wrapped.x, wrapped.y, cut.x,
             cut.y, (int)(remaining - text), (int)(wrapAt - text));
    }
  }
}

static void fontAtlases()
{
  {
    // every table of glyph ranges, hashed
    ImFontAtlas atlas;
    const ImWchar* tables[] = {atlas.GetGlyphRangesDefault(),  atlas.GetGlyphRangesKorean(),   atlas.GetGlyphRangesJapanese(),
                               atlas.GetGlyphRangesChinese(),  atlas.GetGlyphRangesCyrillic(), atlas.GetGlyphRangesThai()};
    for (int i = 0; i < 6; ++i)
    {
      int count = 0;
      uint64_t hash = hashStart;
      for (const ImWchar* range = tables[i]; *range; ++range, ++count)
        hash = hashU32(hash, *range);
      printf("glyph ranges %d: %d values %016llx\n", i, count, (unsigned long long)hash);
    }
  }
  {
    ImFontAtlas atlas;
    atlas.AddFontDefault();
    reportAtlas("default", &atlas);
  }
  {
    // the default font at other sizes and settings, and twice merged
    ImFontAtlas atlas;
    ImFontConfig config;
    config.SizePixels = 20.0f;
    config.OversampleH = 3;
    config.OversampleV = 2;
    atlas.AddFontDefault(&config);
    ImFontConfig snapped;
    snapped.SizePixels = 9.5f;
    snapped.PixelSnapH = true;
    snapped.GlyphExtraSpacing = ImVec2(1.0f, 0.0f);
    snapped.GlyphOffset = ImVec2(0.5f, -1.0f);
    atlas.AddFontDefault(&snapped);
    atlas.TexDesiredWidth = 256;
    atlas.TexGlyphPadding = 2;
    reportAtlas("default sizes", &atlas);
  }
  // each font of the list, alone, with its default glyph ranges
  for (int i = 0; i < fontCount; ++i)
  {
    ImFontAtlas atlas;
    ImFontConfig config;
    config.OversampleH = 1 + i % 3;
    config.OversampleV = 1 + i % 2;
    config.RasterizerMultiply = i % 4 == 0 ? 1.5f : 1.0f;
    if (!atlas.AddFontFromFileTTF(fontPaths[i], 13.0f + (float)(i % 5) * 2.5f, &config))
    {
      printf("atlas %s: not loaded\n", baseName(fontPaths[i]));
      continue;
    }
    reportAtlas(baseName(fontPaths[i]), &atlas);
  }
  // ranges of other scripts, merged into the default font, and custom rectangles
  const char* noto = fontNamed("NotoSans-Regular.ttf");
  const char* japanese = fontNamed("MPLUS1p-Regular.ttf");
  const char* thai = fontNamed("NotoSansThai-Regular.ttf");
  const char* chinese = fontNamed("NotoSansCJKsc-Regular.ttf");
  if (noto && japanese && thai && chinese)
  {
    ImFontAtlas atlas;
    atlas.AddFontDefault();
    ImFontConfig merge;
    merge.MergeMode = true;
    merge.GlyphOffset = ImVec2(0.0f, 1.0f);
    atlas.AddFontFromFileTTF(noto, 13.0f, &merge, atlas.GetGlyphRangesCyrillic());
    atlas.AddFontFromFileTTF(japanese, 14.0f, &merge, atlas.GetGlyphRangesJapanese());
    ImFontConfig thaiConfig;
    thaiConfig.OversampleH = 2;
    ImFont* thaiFont = atlas.AddFontFromFileTTF(thai, 18.0f, &thaiConfig, atlas.GetGlyphRangesThai());
    // CJK ideographs the builder collects from text and ranges, as a font of their own
    ImFontAtlas::GlyphRangesBuilder builder;
    builder.AddText("\xe4\xb8\x96\xe7\x95\x8c\xe4\xbd\xa0\xe5\xa5\xbd \xe5\xb7\xa5\xe5\x8e\x82 abc");
    static const ImWchar extra[] = {0x4E00, 0x4E7F, 0x5DE5, 0x5DE5, 0};
    builder.AddRanges(extra);
    builder.AddChar(0x6C34);
    static ImVector<ImWchar> built;
    builder.BuildRanges(&built);
    printf("built ranges: %d values\n", built.Size);
    atlas.AddFontFromFileTTF(chinese, 16.0f, NULL, built.Data);
    int regular = atlas.AddCustomRectRegular(0x10000, 20, 30);
    int square = atlas.AddCustomRectRegular(0x10001, 7, 7);
    int glyph = atlas.AddCustomRectFontGlyph(thaiFont, 0xE000, 13, 13, 15.0f, ImVec2(1.0f, -2.0f));
    printf("custom rects %d %d %d\n", regular, square, glyph);
    reportAtlas("merged scripts", &atlas);
    ImVec2 uv0, uv1;
    atlas.CalcCustomRectUV(&atlas.CustomRects[regular], &uv0, &uv1);
    printf("custom rect uv %.9g %.9g %.9g %.9g\n", uv0.x, uv0.y, uv1.x, uv1.y);
    const ImFontGlyph* found = thaiFont->FindGlyph(0xE000);
    printf("custom glyph %s, advance %.9g\n", found ? "found" : "missing", found ? found->AdvanceX : 0.0f);
  }
  {
    // a font from memory, compressed by imgui's own compressor of the default font (its base85), and one the atlas
    // does not own
    ImFontAtlas atlas;
    ImFontConfig config;
    config.SizePixels = 15.0f;
    atlas.AddFontDefault(&config);
    if (noto)
    {
      int size = 0;
      void* data = ImFileLoadToMemory(noto, "rb", &size, 0);
      ImFontConfig notOwned;
      notOwned.FontDataOwnedByAtlas = false;
      atlas.AddFontFromMemoryTTF(data, size, 21.0f, &notOwned, atlas.GetGlyphRangesDefault());
      atlas.TexDesiredWidth = 1024;
      reportAtlas("memory", &atlas);
      atlas.Clear();
      ImGui::MemFree(data);
    }
  }
}

// The input script's keys, as io.KeysDown indexes them.
enum Key
{
  KeyNone,
  KeyTab,
  KeyLeft,
  KeyRight,
  KeyUp,
  KeyDown,
  KeyPageUp,
  KeyPageDown,
  KeyHome,
  KeyEnd,
  KeyDelete,
  KeyBackspace,
  KeyEnter,
  KeyEscape,
  KeyA,
  KeyC,
  KeyV,
  KeyX,
  KeyY,
  KeyZ
};

static char clipboard[4096] = "";

static const char* getClipboard(void*)
{
  return clipboard;
}

static void setClipboard(void*, const char* text)
{
  snprintf(clipboard, sizeof(clipboard), "%s", text);
}

static int imeX = -1, imeY = -1;

static void imePosition(int x, int y)
{
  imeX = x;
  imeY = y;
}

static ImFontAtlas uiAtlas;
static ImFont* secondFont = NULL;

static void setUpContext(const char* iniFile)
{
  ImGuiIO& io = ImGui::GetIO();
  io.DisplaySize = ImVec2(1600.0f, 2300.0f); // (tall enough for the harness window: no widget is scrolled out of sight)
  io.DeltaTime = 1.0f / 60.0f;
  io.IniFilename = iniFile;
  io.LogFilename = NULL;
  io.Fonts = &uiAtlas;
  io.KeyMap[ImGuiKey_Tab] = KeyTab;
  io.KeyMap[ImGuiKey_LeftArrow] = KeyLeft;
  io.KeyMap[ImGuiKey_RightArrow] = KeyRight;
  io.KeyMap[ImGuiKey_UpArrow] = KeyUp;
  io.KeyMap[ImGuiKey_DownArrow] = KeyDown;
  io.KeyMap[ImGuiKey_PageUp] = KeyPageUp;
  io.KeyMap[ImGuiKey_PageDown] = KeyPageDown;
  io.KeyMap[ImGuiKey_Home] = KeyHome;
  io.KeyMap[ImGuiKey_End] = KeyEnd;
  io.KeyMap[ImGuiKey_Delete] = KeyDelete;
  io.KeyMap[ImGuiKey_Backspace] = KeyBackspace;
  io.KeyMap[ImGuiKey_Enter] = KeyEnter;
  io.KeyMap[ImGuiKey_Escape] = KeyEscape;
  io.KeyMap[ImGuiKey_A] = KeyA;
  io.KeyMap[ImGuiKey_C] = KeyC;
  io.KeyMap[ImGuiKey_V] = KeyV;
  io.KeyMap[ImGuiKey_X] = KeyX;
  io.KeyMap[ImGuiKey_Y] = KeyY;
  io.KeyMap[ImGuiKey_Z] = KeyZ;
  io.GetClipboardTextFn = getClipboard;
  io.SetClipboardTextFn = setClipboard;
  io.ClipboardUserData = NULL;
  io.ImeSetInputScreenPosFn = imePosition;
  io.ImeWindowHandle = NULL;
  io.RenderDrawListsFn = NULL;
  io.OptMacOSXBehaviors = false;
}

static void buildUiAtlas()
{
  uiAtlas.Clear();
  uiAtlas.AddFontDefault();
  secondFont = NULL;
  if (const char* noto = fontNamed("NotoSans-Regular.ttf"))
    secondFont = uiAtlas.AddFontFromFileTTF(noto, 18.0f);
  unsigned char* pixels = NULL;
  int width = 0, height = 0;
  uiAtlas.GetTexDataAsRGBA32(&pixels, &width, &height);
  uiAtlas.TexID = (ImTextureID)(intptr_t)1;
  if (secondFont)
  {
    // (the second font's Q drawn as its O, a snowman as its W, and what it lacks as a star)
    secondFont->AddRemapChar('Q', 'O');
    secondFont->AddRemapChar(0x2603, 'W');
    secondFont->SetFallbackChar('*');
  }
  printf("ui atlas %dx%d %016llx\n", width, height, (unsigned long long)hashBytes(hashStart, pixels, (size_t)width * height * 4));
}

// The rectangles of the harness's widgets, by name, as the last frame drew them: the script's targets.
struct Target
{
  char name[48];
  ImVec2 min, max;
  bool visible;
};
static Target targets[256];
static int targetCount = 0;

static void setTarget(const char* name, ImVec2 min, ImVec2 max, bool visible)
{
  for (int i = 0; i < targetCount; ++i)
    if (strcmp(targets[i].name, name) == 0)
    {
      targets[i].min = min;
      targets[i].max = max;
      targets[i].visible = visible;
      return;
    }
  if (targetCount == 256)
    return;
  snprintf(targets[targetCount].name, sizeof(targets[targetCount].name), "%s", name);
  targets[targetCount].min = min;
  targets[targetCount].max = max;
  targets[targetCount].visible = visible;
  ++targetCount;
}

// The last item's rectangle as a target.
static void record(const char* name)
{
  setTarget(name, ImGui::GetItemRectMin(), ImGui::GetItemRectMax(), ImGui::IsItemVisible());
}

// The current window's rectangle as a target (its title bar, borders and resize grip).
static void recordWindow(const char* name)
{
  ImVec2 pos = ImGui::GetWindowPos(), size = ImGui::GetWindowSize();
  setTarget(name, pos, ImVec2(pos.x + size.x, pos.y + size.y), true);
}

// The current window's scrollbars as targets, NAME scroll x and NAME scroll y, where it has them: as 1.53's
// Scrollbar() hits them, inside the border and 3 pixels in from each end.
static void recordScrollbars(const char* name)
{
  ImGuiWindow* window = ImGui::GetCurrentWindow();
  float bar = ImGui::GetStyle().ScrollbarSize, inset = window->WindowBorderSize + 3.0f;
  ImVec2 min = window->Pos, max = ImVec2(window->Pos.x + window->Size.x, window->Pos.y + window->Size.y);
  char label[48];
  snprintf(label, sizeof(label), "%s scroll x", name);
  setTarget(label, ImVec2(min.x + inset, max.y - bar + 3.0f), ImVec2(max.x - (window->ScrollbarY ? bar : 0.0f) - inset, max.y - inset),
            window->ScrollbarX);
  snprintf(label, sizeof(label), "%s scroll y", name);
  setTarget(label, ImVec2(max.x - bar + 3.0f, min.y + inset), ImVec2(max.x - inset, max.y - (window->ScrollbarX ? bar : 0.0f) - inset),
            window->ScrollbarY);
}

// The point at (fx, fy) of a target's rectangle (0.5, 0.5 its centre), or false if no frame drew it or it was out of
// sight.
static bool pointOf(const char* name, float fx, float fy, ImVec2* point)
{
  for (int i = 0; i < targetCount; ++i)
    if (strcmp(targets[i].name, name) == 0)
    {
      if (!targets[i].visible)
        return false;
      point->x = (float)(int)(targets[i].min.x + (targets[i].max.x - targets[i].min.x) * fx);
      point->y = (float)(int)(targets[i].min.y + (targets[i].max.y - targets[i].min.y) * fy);
      return true;
    }
  return false;
}

// The harness's widgets' state.
static int pressCount = 0;
static bool checked = true;
static unsigned int flagBits = 5;
static int radio = 1;
static char nameText[64] = "kpp";
static char hexText[32] = "";
static char passwordText[32] = "secret";
static char callbackText[64] = "";
static char multilineText[1024] = "First line\nSecond line, longer than the first one\n\tTabbed\nLast";
static char readOnlyText[64] = "read only";
static char filterText[64] = "";
static float floatValue = 1.5f;
static int intValue = 42;
static float float3[3] = {0.1f, 0.2f, 0.3f};
static int int2[2] = {7, -7};
static float sliderValue = 0.25f;
static int sliderInt = 3;
static float angle = 0.5f;
static float vertical = 0.7f;
static float powerValue = 2.0f;
static float powerBoth = -2.5f; // (a power slider across 0: each side its own curve)
static float dragValue = 10.0f;
static int dragInt = 50;
static float rangeMin = 10.0f, rangeMax = 90.0f;
static int dragInt2[2] = {1, 2};
static float color3[3] = {1.0f, 0.5f, 0.25f};
static float hexColor[3] = {0.25f, 0.5f, 0.75f};
static float color4[4] = {0.2f, 0.4f, 0.6f, 0.8f};
static float pickerColor[4] = {0.9f, 0.1f, 0.3f, 1.0f};
static int comboItem = 1;
static int zeroComboItem = 0;
static int customCombo = 2;
static int listItem = 2;
static bool selected[4] = {false, true, false, false};
static bool headerOpen = true;
static int menuChoice = 0;
static bool menuToggle = false;
static int popupChoice = -1;
static int modalCount = 0;
static int dropped = -1;
static int callbackCalls = 0;
static int constraintCalls = 0;
static bool focusName = false;
static int scrollTo = -1;
static bool logging = false;
static float plotValues[32];
static bool overlayOpen = true;
static bool styleOpen = true;
static bool demoOpen = true;
static bool metricsOpen = true;

static int textCallback(ImGuiTextEditCallbackData* data)
{
  ++callbackCalls;
  if (data->EventFlag == ImGuiInputTextFlags_CallbackCharFilter)
  {
    if (data->EventChar == 'x')
      return 1;
    if (data->EventChar >= 'a' && data->EventChar <= 'z')
      data->EventChar = (ImWchar)(data->EventChar - 'a' + 'A');
    return 0;
  }
  if (data->EventFlag == ImGuiInputTextFlags_CallbackCompletion)
  {
    data->InsertChars(data->CursorPos, "..");
    return 0;
  }
  if (data->EventFlag == ImGuiInputTextFlags_CallbackHistory)
  {
    data->DeleteChars(0, data->BufTextLen);
    data->InsertChars(0, data->EventKey == ImGuiKey_UpArrow ? "UP" : "DOWN");
    data->SelectionStart = 0;
    data->SelectionEnd = data->BufTextLen;
    return 0;
  }
  if (data->EventFlag == ImGuiInputTextFlags_CallbackAlways && data->BufTextLen > 20)
  {
    data->DeleteChars(20, data->BufTextLen - 20);
    data->BufDirty = true;
  }
  return 0;
}

// A window that keeps its width and height equal, and its size a multiple of 10.
static void squareConstraint(ImGuiSizeConstraintCallbackData* data)
{
  ++constraintCalls;
  float side = data->DesiredSize.x > data->DesiredSize.y ? data->DesiredSize.x : data->DesiredSize.y;
  side = (float)(int)(side / 10.0f) * 10.0f;
  data->DesiredSize = ImVec2(side, side);
}

static const char* comboItems[] = {"Apple", "Banana", "Cherry", "Kiwi", "Mango", "Orange", "Pear", "Plum"};

static void widgetsWindow()
{
  ImGui::SetNextWindowPos(ImVec2(10.0f, 30.0f), ImGuiCond_FirstUseEver);
  ImGui::SetNextWindowSize(ImVec2(420.0f, 2250.0f), ImGuiCond_FirstUseEver);
  if (!ImGui::Begin("Harness", NULL, ImGuiWindowFlags_MenuBar))
  {
    ImGui::End();
    return;
  }
  recordWindow("window");
  if (ImGui::BeginMenuBar())
  {
    // (a menu's label is recorded while it is closed: once open, the last item is its popup window's)
    if (ImGui::BeginMenu("File"))
    {
      if (ImGui::MenuItem("New", "Ctrl+N"))
        menuChoice = 1;
      record("item new");
      if (ImGui::MenuItem("Toggle", NULL, &menuToggle))
        menuChoice = 2;
      record("item toggle");
      ImGui::MenuItem("Disabled", NULL, false, false);
      if (ImGui::BeginMenu("More"))
      {
        if (ImGui::MenuItem("Deep"))
          menuChoice = 3;
        record("item deep");
        ImGui::EndMenu();
      }
      else
        record("menu more");
      ImGui::EndMenu();
    }
    else
      record("menu file");
    ImGui::EndMenuBar();
  }
  ImGui::Text("Frame %d, time %.3f, %d presses, menu %d", ImGui::GetFrameCount(), ImGui::GetTime(), pressCount, menuChoice);
  if (ImGui::Button("Press me"))
    ++pressCount;
  record("button");
  if (ImGui::IsItemHovered())
    ImGui::SetTooltip("Pressed %d times", pressCount);
  ImGui::SameLine();
  if (ImGui::SmallButton("Small"))
    pressCount += 10;
  record("small");
  ImGui::SameLine(0.0f, 20.0f);
  ImGui::PushButtonRepeat(true);
  if (ImGui::Button("Repeat"))
    ++pressCount;
  ImGui::PopButtonRepeat();
  record("repeat");
  ImGui::SameLine();
  ImGui::Checkbox("Check", &checked);
  record("check");
  ImGui::CheckboxFlags("Bit 1", &flagBits, 2);
  record("flags");
  ImGui::SameLine();
  ImGui::RadioButton("One", &radio, 0);
  record("radio one");
  ImGui::SameLine();
  ImGui::RadioButton("Two", &radio, 1);
  ImGui::SameLine();
  if (ImGui::RadioButton("Three", radio == 2))
    radio = 2;
  record("radio three");

  if (focusName)
  {
    ImGui::SetKeyboardFocusHere();
    focusName = false;
  }
  ImGui::InputText("Name", nameText, sizeof(nameText));
  record("name");
  ImGui::InputText("Hex", hexText, sizeof(hexText), ImGuiInputTextFlags_CharsHexadecimal | ImGuiInputTextFlags_CharsUppercase);
  record("hex");
  ImGui::InputText("Password", passwordText, sizeof(passwordText), ImGuiInputTextFlags_Password | ImGuiInputTextFlags_CharsNoBlank);
  record("password");
  ImGui::InputText("Callback", callbackText, sizeof(callbackText),
                   ImGuiInputTextFlags_CallbackCharFilter | ImGuiInputTextFlags_CallbackCompletion | ImGuiInputTextFlags_CallbackHistory |
                     ImGuiInputTextFlags_CallbackAlways,
                   textCallback);
  record("callback");
  ImGui::InputTextMultiline("Notes", multilineText, sizeof(multilineText), ImVec2(-1.0f, ImGui::GetTextLineHeight() * 5),
                            ImGuiInputTextFlags_AllowTabInput);
  record("notes");
  ImGui::InputText("Read only", readOnlyText, sizeof(readOnlyText), ImGuiInputTextFlags_ReadOnly | ImGuiInputTextFlags_AutoSelectAll);
  record("readonly");
  ImGui::InputFloat("Float", &floatValue, 0.25f, 1.0f, 2);
  record("float");
  ImGui::InputInt("Int", &intValue, 1, 100, ImGuiInputTextFlags_EnterReturnsTrue);
  record("int");
  ImGui::InputFloat3("Float3", float3);
  ImGui::InputInt2("Int2", int2);
  ImGui::SliderFloat("Slide", &sliderValue, 0.0f, 1.0f, "ratio %.3f");
  record("slider");
  ImGui::SliderInt("Slide int", &sliderInt, -10, 10);
  record("slider int");
  ImGui::SliderAngle("Angle", &angle);
  record("angle");
  ImGui::SliderFloat("Power", &powerValue, 0.01f, 100.0f, "%.4f", 3.0f);
  record("power");
  ImGui::SliderFloat("Power both", &powerBoth, -10.0f, 10.0f, "%.4f", 2.0f);
  record("power both");
  ImGui::DragFloat("Drag", &dragValue, 0.5f, -100.0f, 100.0f);
  record("drag");
  ImGui::DragInt("Drag int", &dragInt, 1.0f, 0, 100, "%.0f%%");
  record("drag int");
  ImGui::DragFloatRange2("Range", &rangeMin, &rangeMax, 0.25f, 0.0f, 100.0f, "Min: %.1f %%", "Max: %.1f %%");
  record("range");
  ImGui::DragInt2("Drag int2", dragInt2);
  ImGui::VSliderFloat("##v", ImVec2(18.0f, 80.0f), &vertical, 0.0f, 1.0f, "");
  record("vertical");
  if (ImGui::IsItemActive() || ImGui::IsItemHovered())
    ImGui::SetTooltip("%.3f", vertical);
  ImGui::SameLine();
  ImGui::BeginGroup();
  ImGui::ColorEdit3("Color", color3);
  record("color");
  ImGui::ColorEdit3("Hex color", hexColor, ImGuiColorEditFlags_HEX);
  record("hex color");
  ImGui::ColorEdit4("Color4", color4, ImGuiColorEditFlags_AlphaBar | ImGuiColorEditFlags_HSV | ImGuiColorEditFlags_Float);
  record("color4");
  ImGui::ColorButton("Swatch", ImVec4(color3[0], color3[1], color3[2], 1.0f));
  record("swatch");
  ImGui::SameLine();
  ImGui::Text("RGB %.3f %.3f %.3f", color3[0], color3[1], color3[2]);
  ImGui::EndGroup();
  ImGui::PushItemWidth(180.0f);
  ImGui::ColorPicker4("Picker", pickerColor, ImGuiColorEditFlags_AlphaBar | ImGuiColorEditFlags_PickerHueWheel);
  record("picker");
  ImGui::PopItemWidth();
  ImGui::Combo("Combo", &comboItem, comboItems, (int)(sizeof(comboItems) / sizeof(comboItems[0])), 4);
  record("combo");
  ImGui::Combo("Zero combo", &zeroComboItem, "first\0second\0third\0\0");
  record("zero combo");
  if (ImGui::BeginCombo("Custom", comboItems[customCombo], ImGuiComboFlags_HeightSmall))
  {
    for (int i = 0; i < 8; ++i)
    {
      if (ImGui::Selectable(comboItems[i], customCombo == i))
        customCombo = i;
      if (customCombo == i)
        ImGui::SetItemDefaultFocus();
    }
    ImGui::EndCombo();
  }
  record("custom combo");
  ImGui::ListBox("List", &listItem, comboItems, 8, 3);
  record("list");
  for (int i = 0; i < 4; ++i)
  {
    char label[32];
    snprintf(label, sizeof(label), "Selectable %d", i);
    if (ImGui::Selectable(label, selected[i], ImGuiSelectableFlags_AllowDoubleClick))
      selected[i] = !selected[i];
    snprintf(label, sizeof(label), "selectable %d", i);
    record(label);
  }
  if (ImGui::TreeNode("Tree"))
  {
    record("tree");
    for (int i = 0; i < 3; ++i)
      if (ImGui::TreeNode((void*)(intptr_t)i, "Child %d", i))
      {
        ImGui::Text("Leaf of %d", i);
        ImGui::BulletText("Bullet %d", i);
        ImGui::TreePop();
      }
    ImGui::TreePop();
  }
  else
    record("tree");
  if (ImGui::CollapsingHeader("Header", &headerOpen))
  {
    record("header");
    ImGui::TextWrapped("A long text that wraps at the edge of the window, as TextWrapped does, with enough words to take several lines.");
    ImGui::TextColored(ImVec4(1.0f, 0.5f, 0.0f, 1.0f), "Colored %d", intValue);
    ImGui::TextDisabled("Disabled");
    ImGui::LabelText("Label", "Value %.2f", floatValue);
    ImGui::Bullet();
    ImGui::SameLine();
    ImGui::TextUnformatted("Unformatted % text");
    ImGui::Value("Bool", checked);
    ImGui::Value("Int", intValue);
    ImGui::Value("Float", floatValue, "%.4f");
  }
  else
    record("header");
  for (int i = 0; i < 32; ++i)
    plotValues[i] = sinf((float)i * 0.3f + (float)ImGui::GetTime()) * (1.0f + (float)i * 0.05f);
  ImGui::PlotLines("Lines", plotValues, 32, 0, "overlay", -1.5f, 1.5f, ImVec2(0.0f, 40.0f));
  record("lines");
  ImGui::PlotHistogram("Histogram", plotValues, 32, 3, NULL, FLT_MAX, FLT_MAX, ImVec2(0.0f, 40.0f));
  record("histogram");
  // (narrower than its values: each column samples a value between two, rounded)
  ImGui::PlotLines("Narrow", plotValues, 32, 0, NULL, -1.5f, 1.5f, ImVec2(23.0f, 30.0f));
  record("narrow");
  ImGui::ProgressBar(sliderValue, ImVec2(-1.0f, 0.0f));
  ImGui::Separator();

  if (ImGui::Button("Open popup"))
    ImGui::OpenPopup("choices");
  record("open popup");
  if (ImGui::BeginPopup("choices"))
  {
    for (int i = 0; i < 3; ++i)
    {
      char label[16];
      snprintf(label, sizeof(label), "Choice %d", i);
      if (ImGui::Selectable(label))
        popupChoice = i;
      snprintf(label, sizeof(label), "choice %d", i);
      record(label);
    }
    ImGui::EndPopup();
  }
  ImGui::SameLine();
  if (ImGui::Button("Open modal"))
    ImGui::OpenPopup("Modal");
  record("open modal");
  if (ImGui::BeginPopupModal("Modal", NULL, ImGuiWindowFlags_AlwaysAutoResize))
  {
    ImGui::Text("A modal window, opened %d times", modalCount);
    if (ImGui::Button("Close"))
    {
      ++modalCount;
      ImGui::CloseCurrentPopup();
    }
    record("close modal");
    ImGui::EndPopup();
  }
  ImGui::SameLine();
  ImGui::Text("Choice %d", popupChoice);
  record("context text");
  if (ImGui::BeginPopupContextItem("context"))
  {
    if (ImGui::Selectable("Reset choice"))
      popupChoice = -1;
    record("reset choice");
    ImGui::EndPopup();
  }

  if (ImGui::Button("Drag me"))
    ++pressCount;
  record("drag source");
  if (ImGui::BeginDragDropSource())
  {
    int payload = intValue;
    ImGui::SetDragDropPayload("HARNESS", &payload, sizeof(payload));
    ImGui::Text("Carrying %d", payload);
    ImGui::EndDragDropSource();
  }
  ImGui::SameLine();
  ImGui::Button("Drop here");
  record("drop target");
  if (ImGui::BeginDragDropTarget())
  {
    if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("HARNESS"))
      dropped = *(const int*)payload->Data;
    ImGui::EndDragDropTarget();
  }
  ImGui::SameLine();
  ImGui::Text("Dropped %d", dropped);

  if (ImGui::Button("Focus name"))
    focusName = true;
  record("focus name");
  ImGui::SameLine();
  if (ImGui::Button("Scroll to 40"))
    scrollTo = 40;
  record("scroll to");
  ImGui::SameLine();
  if (ImGui::Button("Log"))
    logging = true;
  record("log");
  if (logging)
    ImGui::LogToClipboard();
  ImGui::Text("Logged line with %d", intValue);
  if (logging)
  {
    ImGui::LogText("%s", " and text only the log has");
    ImGui::LogFinish();
    logging = false;
  }

  static ImGuiTextFilter filter;
  filter.Draw("Filter", 150.0f);
  record("filter");
  for (int i = 0; i < 8; ++i)
    if (filter.PassFilter(comboItems[i]))
      ImGui::BulletText("%s", comboItems[i]);

  ImGui::BeginChild("Scrolling", ImVec2(0.0f, 120.0f), true, ImGuiWindowFlags_HorizontalScrollbar);
  recordWindow("child");
  recordScrollbars("child");
  for (int i = 0; i < 60; ++i)
  {
    ImGui::Text("%04d: a line of the scrolling child, long enough to scroll it sideways as well", i);
    if (scrollTo == i)
    {
      ImGui::SetScrollHere(0.25f);
      scrollTo = -1;
    }
  }
  ImGui::EndChild();
  ImGui::BeginChild("Clipped", ImVec2(0.0f, 100.0f), true);
  recordWindow("clipped");
  recordScrollbars("clipped");
  ImGuiListClipper clipper(10000, ImGui::GetTextLineHeightWithSpacing());
  while (clipper.Step())
    for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i)
      ImGui::Text("Clipped line %d of 10000", i);
  ImGui::EndChild();

  ImGui::Columns(3, "columns", true);
  // (the border between the first two columns, a line high)
  float border = ImGui::GetWindowPos().x + ImGui::GetColumnOffset(1);
  ImVec2 top = ImGui::GetCursorScreenPos();
  setTarget("column", ImVec2(border - 2.0f, top.y), ImVec2(border + 2.0f, top.y + ImGui::GetTextLineHeight()), true);
  for (int i = 0; i < 9; ++i)
  {
    ImGui::Text("Cell %d", i);
    if (i % 3 == 2)
      ImGui::Button("Wide button", ImVec2(-1.0f, 0.0f));
    ImGui::NextColumn();
  }
  ImGui::Columns(1);

  ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.6f, 0.2f, 0.2f, 1.0f));
  ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 6.0f);
  ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(8.0f, 2.0f));
  ImGui::Button("Styled");
  ImGui::PopStyleVar(2);
  ImGui::PopStyleColor();
  if (secondFont)
  {
    ImGui::PushFont(secondFont);
    ImGui::Text("The second font, %s", secondFont->GetDebugName());
    ImGui::PopFont();
  }
  ImGui::SetWindowFontScale(1.25f);
  ImGui::Text("Scaled by 1.25");
  ImGui::SetWindowFontScale(1.0f);
  ImGui::Image((ImTextureID)(intptr_t)2, ImVec2(64.0f, 32.0f), ImVec2(0.0f, 0.0f), ImVec2(1.0f, 1.0f), ImVec4(1.0f, 1.0f, 1.0f, 0.5f),
               ImVec4(1.0f, 0.0f, 0.0f, 1.0f));
  ImGui::SameLine();
  if (ImGui::ImageButton((ImTextureID)(intptr_t)3, ImVec2(24.0f, 24.0f), ImVec2(0.25f, 0.25f), ImVec2(0.75f, 0.75f), 3))
    ++pressCount;
  record("image button");
  ImGui::Indent(30.0f);
  ImGui::AlignTextToFramePadding();
  ImGui::Text("Indented");
  ImGui::Unindent(30.0f);
  ImGui::Dummy(ImVec2(10.0f, 10.0f));
  ImGui::NewLine();
  ImGui::ShowStyleSelector("Style##selector");
  record("style selector");
  ImGui::ShowFontSelector("Font##selector");
  record("font selector");
  ImGui::End();
}

static void drawCallback(const ImDrawList*, const ImDrawCmd*)
{
}

// A canvas drawn with the draw list's primitives, anti-aliased and not.
static void canvasWindow(int frame)
{
  ImGui::SetNextWindowPos(ImVec2(440.0f, 720.0f), ImGuiCond_FirstUseEver);
  ImGui::SetNextWindowSize(ImVec2(330.0f, 340.0f), ImGuiCond_FirstUseEver);
  if (!ImGui::Begin("Canvas"))
  {
    ImGui::End();
    return;
  }
  recordWindow("canvas");
  ImDrawList* list = ImGui::GetWindowDrawList();
  ImVec2 at = ImGui::GetCursorScreenPos();
  ImGuiStyle& style = ImGui::GetStyle();
  bool lines = style.AntiAliasedLines, fill = style.AntiAliasedFill;
  style.AntiAliasedLines = frame % 3 != 1;
  style.AntiAliasedFill = frame % 3 != 2;
  float t = (float)(frame % 60) / 60.0f;
  ImU32 red = IM_COL32(255, 0, 0, 255), green = IM_COL32(0, 255, 0, 200), blue = ImColor(0.2f, 0.4f, 1.0f, 0.75f);
  list->AddLine(ImVec2(at.x, at.y), ImVec2(at.x + 100.0f, at.y + 30.0f * t), red, 1.0f);
  list->AddLine(ImVec2(at.x, at.y + 5.0f), ImVec2(at.x + 100.0f, at.y + 40.0f), green, 3.5f);
  list->AddRect(ImVec2(at.x + 110.0f, at.y), ImVec2(at.x + 160.0f, at.y + 40.0f), blue, 6.0f, ImDrawCornerFlags_TopLeft | ImDrawCornerFlags_BotRight, 2.0f);
  list->AddRectFilled(ImVec2(at.x + 170.0f, at.y), ImVec2(at.x + 220.0f, at.y + 40.0f), green, 10.0f);
  list->AddRectFilled(ImVec2(at.x + 225.0f, at.y), ImVec2(at.x + 250.0f, at.y + 40.0f), red, 0.0f);
  list->AddRectFilledMultiColor(ImVec2(at.x + 255.0f, at.y), ImVec2(at.x + 300.0f, at.y + 40.0f), red, green, blue, IM_COL32_WHITE);
  list->AddQuad(ImVec2(at.x, at.y + 50.0f), ImVec2(at.x + 40.0f, at.y + 45.0f), ImVec2(at.x + 50.0f, at.y + 90.0f), ImVec2(at.x + 5.0f, at.y + 80.0f), red, 2.0f);
  list->AddQuadFilled(ImVec2(at.x + 60.0f, at.y + 50.0f), ImVec2(at.x + 100.0f, at.y + 45.0f), ImVec2(at.x + 110.0f, at.y + 90.0f),
                      ImVec2(at.x + 65.0f, at.y + 80.0f), blue);
  list->AddTriangle(ImVec2(at.x + 120.0f, at.y + 90.0f), ImVec2(at.x + 140.0f, at.y + 50.0f), ImVec2(at.x + 160.0f, at.y + 90.0f), green, 1.5f);
  list->AddTriangleFilled(ImVec2(at.x + 170.0f, at.y + 90.0f), ImVec2(at.x + 190.0f, at.y + 50.0f), ImVec2(at.x + 210.0f, at.y + 90.0f), red);
  list->AddCircle(ImVec2(at.x + 235.0f, at.y + 70.0f), 20.0f + 5.0f * t, blue, 12, 1.0f);
  list->AddCircle(ImVec2(at.x + 280.0f, at.y + 70.0f), 18.0f, red, 32, 4.0f);
  list->AddCircleFilled(ImVec2(at.x + 30.0f, at.y + 120.0f), 15.0f, green, 24);
  list->AddText(ImVec2(at.x + 60.0f, at.y + 105.0f), IM_COL32_WHITE, "AddText, default font");
  if (secondFont)
  {
    ImVec4 clip(at.x + 60.0f, at.y + 120.0f, at.x + 200.0f, at.y + 160.0f);
    list->AddText(secondFont, 20.0f + 4.0f * t, ImVec2(at.x + 60.0f, at.y + 120.0f), red,
                  "Wrapped and clipped text of the second font: Quiet Queue \xe2\x98\x83 \xee\x80\x80", NULL, 120.0f, &clip);
  }
  list->AddImage((ImTextureID)(intptr_t)2, ImVec2(at.x + 210.0f, at.y + 100.0f), ImVec2(at.x + 250.0f, at.y + 140.0f), ImVec2(0.0f, 0.0f),
                 ImVec2(1.0f, 1.0f), blue);
  list->AddImageQuad((ImTextureID)(intptr_t)3, ImVec2(at.x + 260.0f, at.y + 100.0f), ImVec2(at.x + 300.0f, at.y + 105.0f),
                     ImVec2(at.x + 295.0f, at.y + 140.0f), ImVec2(at.x + 255.0f, at.y + 135.0f));
  ImVec2 points[7];
  for (int i = 0; i < 7; ++i)
    points[i] = ImVec2(at.x + 10.0f + (float)i * 15.0f, at.y + 175.0f + ((i % 2) ? 15.0f : -5.0f) * (1.0f + t));
  list->AddPolyline(points, 7, blue, false, 1.0f);
  list->AddPolyline(points, 7, red, true, 2.5f);
  ImVec2 convex[5] = {ImVec2(at.x + 130.0f, at.y + 170.0f), ImVec2(at.x + 160.0f, at.y + 165.0f), ImVec2(at.x + 175.0f, at.y + 185.0f),
                      ImVec2(at.x + 150.0f, at.y + 200.0f), ImVec2(at.x + 125.0f, at.y + 190.0f)};
  list->AddConvexPolyFilled(convex, 5, green);
  list->AddBezierCurve(ImVec2(at.x + 190.0f, at.y + 200.0f), ImVec2(at.x + 210.0f, at.y + 140.0f), ImVec2(at.x + 260.0f, at.y + 220.0f),
                       ImVec2(at.x + 300.0f, at.y + 160.0f), IM_COL32(255, 255, 0, 255), 2.0f, frame % 2 == 0 ? 0 : 20);
  list->PathClear();
  list->PathArcTo(ImVec2(at.x + 40.0f, at.y + 240.0f), 25.0f, 0.0f, 3.14159265f * (0.5f + t), 16);
  list->PathStroke(red, false, 2.0f);
  list->PathArcToFast(ImVec2(at.x + 100.0f, at.y + 240.0f), 20.0f, 0, 9);
  list->PathFillConvex(blue);
  list->PathRect(ImVec2(at.x + 130.0f, at.y + 220.0f), ImVec2(at.x + 180.0f, at.y + 260.0f), 8.0f, ImDrawCornerFlags_All);
  list->PathStroke(green, true, 1.0f);
  list->PathLineTo(ImVec2(at.x + 190.0f, at.y + 260.0f));
  list->PathBezierCurveTo(ImVec2(at.x + 210.0f, at.y + 200.0f), ImVec2(at.x + 240.0f, at.y + 280.0f), ImVec2(at.x + 260.0f, at.y + 220.0f), 0);
  list->PathStroke(IM_COL32_WHITE, false, 1.5f);
  list->ChannelsSplit(2);
  list->ChannelsSetCurrent(1);
  list->AddRectFilled(ImVec2(at.x + 270.0f, at.y + 220.0f), ImVec2(at.x + 300.0f, at.y + 250.0f), red);
  list->ChannelsSetCurrent(0);
  list->AddRectFilled(ImVec2(at.x + 280.0f, at.y + 230.0f), ImVec2(at.x + 310.0f, at.y + 260.0f), blue);
  list->ChannelsMerge();
  list->PushClipRect(ImVec2(at.x, at.y + 200.0f), ImVec2(at.x + 50.0f, at.y + 210.0f), true);
  list->AddRectFilled(ImVec2(at.x - 10.0f, at.y + 195.0f), ImVec2(at.x + 80.0f, at.y + 215.0f), green);
  list->PopClipRect();
  // a callback command (a renderer would call it), a rounded image, text faded by its alpha, one character alone
  list->AddCallback(drawCallback, NULL);
  list->AddImageRounded((ImTextureID)(intptr_t)4, ImVec2(at.x + 200.0f, at.y + 265.0f), ImVec2(at.x + 260.0f, at.y + 300.0f), ImVec2(0.0f, 0.0f),
                        ImVec2(1.0f, 1.0f), blue, 8.0f + 4.0f * t, ImDrawCornerFlags_Top | ImDrawCornerFlags_BotLeft);
  int first = list->VtxBuffer.Size;
  list->AddText(ImVec2(at.x + 10.0f, at.y + 280.0f), IM_COL32_WHITE, "Fading text");
  ImGui::ShadeVertsLinearAlphaGradientForLeftToRightText(list->VtxBuffer.Data + first, list->VtxBuffer.Data + list->VtxBuffer.Size, at.x + 10.0f,
                                                         at.x + 90.0f);
  ImGui::GetFont()->RenderChar(list, 26.0f, ImVec2(at.x + 100.0f, at.y + 270.0f), red, (unsigned short)('A' + frame % 26));
  ImGui::Dummy(ImVec2(310.0f, 305.0f));
  style.AntiAliasedLines = lines;
  style.AntiAliasedFill = fill;
  ImGui::End();
}

// Windows sized by a callback, auto-resized, without decorations, and with an ### identifier.
static void layoutWindows(int frame)
{
  ImGui::SetNextWindowPos(ImVec2(790.0f, 720.0f), ImGuiCond_FirstUseEver);
  ImGui::SetNextWindowSizeConstraints(ImVec2(100.0f, 100.0f), ImVec2(400.0f, 400.0f), squareConstraint);
  if (ImGui::Begin("Square"))
  {
    recordWindow("square");
    ImGui::Text("%.0f x %.0f", ImGui::GetWindowWidth(), ImGui::GetWindowHeight());
  }
  ImGui::End();
  ImGui::SetNextWindowPos(ImVec2(1200.0f, 720.0f), ImGuiCond_Always);
  ImGui::SetNextWindowContentSize(ImVec2(400.0f, 0.0f));
  ImGui::SetNextWindowSize(ImVec2(200.0f, 120.0f), ImGuiCond_Always);
  if (frame == 40)
    ImGui::SetNextWindowCollapsed(true);
  if (frame == 60)
    ImGui::SetNextWindowCollapsed(false);
  char title[64];
  snprintf(title, sizeof(title), "Frame %d###titled", frame);
  if (ImGui::Begin(title, NULL, ImGuiWindowFlags_HorizontalScrollbar))
  {
    recordWindow("titled");
    ImGui::Text("Content 400 wide, scroll %.1f of %.1f", ImGui::GetScrollX(), ImGui::GetScrollMaxX());
    ImGui::SetScrollX((float)(frame % 50) * 2.0f);
  }
  ImGui::End();
  ImGui::SetNextWindowPos(ImVec2(1590.0f, 2290.0f), ImGuiCond_Always, ImVec2(1.0f, 1.0f));
  // (1.53's background alpha is the obsolete Begin's: the game's imgui has the obsolete functions)
  if (ImGui::Begin("Overlay", &overlayOpen, ImVec2(0.0f, 0.0f), 0.3f,
                   ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoMove |
                     ImGuiWindowFlags_NoSavedSettings))
  {
    ImGui::Text("Mouse %.1f, %.1f", ImGui::GetIO().MousePos.x, ImGui::GetIO().MousePos.y);
    ImGui::Text("Ime %d, %d; %d callbacks, %d constraints", imeX, imeY, callbackCalls, constraintCalls);
  }
  ImGui::End();
  if (ImGui::BeginMainMenuBar())
  {
    if (ImGui::BeginMenu("Main"))
    {
      if (ImGui::MenuItem("Show demo", NULL, demoOpen))
        demoOpen = !demoOpen;
      record("main demo");
      ImGui::EndMenu();
    }
    else
      record("main menu");
    ImGui::EndMainMenuBar();
  }
}

// The interface the other windows leave out: storages, IDs, cursor and window queries, tree nodes pushed and
// formatted, a splitter, an arrow button, a drop target over a rectangle, a context menu on the void, logging to
// stdout and to a file, colors and styles. What it reads is shown as text, so each frame's draw data has it.
static ImGuiStorage apiStorage;
static float splitTop = 50.0f, splitBottom = 50.0f;
static int arrowPresses = 0;
static int voidChoice = -1;
static int customDropped = -1;
static float picker3[3] = {0.5f, 0.25f, 0.75f};

// TreeNodeV's callers: variadic functions of the harness's own.
static bool treeNodeNamed(const char* id, const char* format, ...)
{
  va_list args;
  va_start(args, format);
  bool open = ImGui::TreeNodeV(id, format, args);
  va_end(args);
  return open;
}

static bool treeNodeAt(const void* id, const char* format, ...)
{
  va_list args;
  va_start(args, format);
  bool open = ImGui::TreeNodeV(id, format, args);
  va_end(args);
  return open;
}

// A log file, printed and removed.
static void printLog(const char* path)
{
  static char text[4096];
  size_t size = 0;
  if (FILE* file = fopen(path, "rb"))
  {
    size = fread(text, 1, sizeof(text) - 1, file);
    fclose(file);
  }
  text[size] = 0;
  printf("log file: %d bytes\n%s\n", (int)size, text);
  remove(path);
}

static void apiWindow(int frame)
{
  if (frame == 58)
    ImGui::SetWindowCollapsed("API", false);
  ImGui::SetNextWindowPos(ImVec2(440.0f, 1100.0f), ImGuiCond_FirstUseEver);
  ImGui::SetNextWindowSize(ImVec2(520.0f, 760.0f), ImGuiCond_FirstUseEver);
  if (frame == 30)
    ImGui::SetNextWindowFocus();
  if (!ImGui::Begin("API"))
  {
    ImGui::End();
    return;
  }
  recordWindow("api");
  ImGuiWindow* window = ImGui::GetCurrentWindow();
  if (frame == 20)
    ImGui::SetWindowFocus("Canvas");
  if (frame == 25)
    ImGui::SetWindowFocus();
  if (frame == 35)
    ImGui::BringWindowToBack(ImGui::FindWindowByName("Canvas"));
  if (frame == 45)
  {
    ImGui::SetWindowPos(ImVec2(445.0f, 1105.0f));
    ImGui::SetWindowSize(ImVec2(525.0f, 765.0f));
  }
  if (frame == 55)
    ImGui::SetWindowCollapsed(true);
  if (frame == 60)
    ImGui::MarkIniSettingsDirty();
  if (frame == 65)
    ImGui::StyleColorsLight();
  if (frame == 66)
    ImGui::StyleColorsClassic();
  if (frame == 67)
    ImGui::StyleColorsDark();
  if (frame == 68)
    ImGui::SetColorEditOptions(ImGuiColorEditFlags_HSV | ImGuiColorEditFlags_Float | ImGuiColorEditFlags_PickerHueWheel);
  if (frame == 90)
    ImGui::SetColorEditOptions(ImGuiColorEditFlags__OptionsDefault);

  apiStorage.SetFloat(1, (float)frame * 0.5f);
  apiStorage.SetBool(2, frame % 2 == 0);
  *apiStorage.GetIntRef(4, 10) += 1;
  *apiStorage.GetFloatRef(5, 1.5f) *= 1.01f;
  bool* flag = apiStorage.GetBoolRef(6, true);
  *flag = !*flag;
  void** pointer = apiStorage.GetVoidPtrRef(7, NULL);
  if (!*pointer)
    *pointer = &apiStorage;
  if (frame == 50)
    apiStorage.SetAllInt(1); // (1: the storage's bools are its ints, and a bool of 3 is undefined)
  ImGui::Text("storage: %.9g %d %d %.9g %d %d, %d pairs", apiStorage.GetFloat(1), apiStorage.GetBool(2), apiStorage.GetInt(4),
              apiStorage.GetFloat(5), apiStorage.GetBool(6), *pointer == &apiStorage, apiStorage.Data.Size);
  // a storage built unsorted, then sorted by its keys
  ImGuiStorage built;
  for (int i = 0; i < 9; ++i)
    built.Data.push_back(ImGuiStorage::Pair((ImGuiID)((unsigned)i * 7919u % 31u), i));
  built.BuildSortByKey();
  char keys[96] = "";
  for (int i = 0; i < built.Data.Size; ++i)
    snprintf(keys + strlen(keys), sizeof(keys) - strlen(keys), " %u=%d", built.Data[i].key, built.Data[i].val_i);
  ImGui::Text("sorted:%s", keys);

  // strings, geometry and IDs
  ImVec2 closest = ImLineClosestPoint(ImVec2(0.0f, 0.0f), ImVec2(10.0f, 5.0f), ImVec2(3.0f, 7.0f));
  ImVec2 nearest = ImTriangleClosestPoint(ImVec2(0.0f, 0.0f), ImVec2(10.0f, 0.0f), ImVec2(0.0f, 10.0f), ImVec2(8.0f, 8.0f));
  const char* idText = "id-range-ignored";
  ImGui::PushID(idText, idText + 8);
  ImGuiID inRange = ImGui::GetID(idText, idText + 2);
  ImGui::PopID();
  ImGui::Text("helpers: %d %d, %.9g %.9g, %.9g %.9g, id %08X", ImStricmp("Hello", "hELLO"), ImStrnicmp("abcd", "ABCE", 3), closest.x, closest.y,
              nearest.x, nearest.y, inRange);

  // the cursor, the window, the keyboard and the mouse
  ImVec2 start = ImGui::GetCursorStartPos(), regionMin = ImGui::GetWindowContentRegionMin();
  ImGui::Text("cursor %.9g %.9g, start %.9g %.9g, region %.9g %.9g, %d columns, collapsed %d", ImGui::GetCursorPosX(), ImGui::GetCursorPosY(),
              start.x, start.y, regionMin.x, regionMin.y, ImGui::GetColumnsCount(), ImGui::IsWindowCollapsed());
  ImGui::Text("enter key %d, down %d, backspace pressed %d", ImGui::GetKeyIndex(ImGuiKey_Enter), ImGui::IsKeyDown(KeyEnter),
              ImGui::GetKeyPressedAmount(KeyBackspace, 0.25f, 0.05f));
  ImVec2 mouse = ImGui::GetMousePos();
  ImGui::Text("any item hovered %d, any window hovered %d, any focused %d, mouse %.9g %.9g", ImGui::IsAnyItemHovered(),
              ImGui::IsAnyWindowHovered(), ImGui::IsAnyWindowFocused(), mouse.x, mouse.y);
  if (frame % 5 == 0)
    ImGui::ResetMouseDragDelta(0);
  ImGui::CaptureMouseFromApp(frame % 100 == 0);
  ImGui::SetCursorPosX(ImGui::GetCursorPosX() + 20.0f);
  ImGui::Text("20 to the right");
  ImGui::SetCursorPos(ImVec2(ImGui::GetCursorPosX() + 5.0f, ImGui::GetCursorPosY() + 3.0f));
  ImGui::Text("tree spacing %.9g", ImGui::GetTreeNodeToLabelSpacing());

  // tree nodes pushed, formatted and with flags
  ImGui::TreePush("pushed");
  ImGui::TreeAdvanceToLabelPos();
  ImGui::Text("at a label's position");
  ImGui::TreePush((void*)(intptr_t)7);
  ImGui::BulletText("pushed twice");
  ImGui::TreePop();
  ImGui::TreePop();
  bool formatted = treeNodeNamed("formatted", "Formatted node %d of %s", frame % 7, "seven");
  record("formatted");
  if (formatted)
  {
    ImGui::Text("by TreeNodeV");
    ImGui::TreePop();
  }
  bool pointed = treeNodeAt((void*)(intptr_t)11, "Node of a pointer %.2f", 1.25f);
  record("pointed");
  if (pointed)
  {
    ImGui::Text("by TreeNodeV of a pointer");
    ImGui::TreePop();
  }
  bool ex = ImGui::TreeNodeEx("Ex", ImGuiTreeNodeFlags_DefaultOpen | ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_OpenOnDoubleClick);
  record("tree ex");
  if (ex)
  {
    ImGui::BulletText("open by default");
    ImGui::TreePop();
  }
  if (ImGui::TreeNodeEx((void*)(intptr_t)3, ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_Bullet | ImGuiTreeNodeFlags_Selected, "Leaf %d", 3))
    ImGui::TreePop();
  ImGui::Text("left of the separator");
  ImGui::SameLine();
  ImGui::VerticalSeparator();
  ImGui::SameLine();
  ImGui::Text("right of it");

  // a splitter between two child windows
  ImVec2 at = ImGui::GetCursorScreenPos();
  ImGui::BeginChild("split top", ImVec2(220.0f, splitTop), true);
  ImGui::Text("top %.0f", splitTop);
  ImGui::EndChild();
  ImRect bar(ImVec2(at.x, at.y + splitTop), ImVec2(at.x + 220.0f, at.y + splitTop + 6.0f));
  ImGui::SplitterBehavior(window->GetID("splitter"), bar, ImGuiAxis_Y, &splitTop, &splitBottom, 20.0f, 20.0f, 2.0f);
  setTarget("splitter", bar.Min, bar.Max, true);
  ImGui::SetCursorScreenPos(ImVec2(at.x, at.y + splitTop + 6.0f));
  ImGui::BeginChild("split bottom", ImVec2(220.0f, splitBottom), true);
  ImGui::Text("bottom %.0f", splitBottom);
  ImGui::EndChild();

  // an arrow button, a picker of three components and a drop target over a rectangle of its own
  if (ImGui::ArrowButton(window->GetID("arrow"), ImGuiDir_Right, ImVec2(4.0f, 4.0f), ImGuiButtonFlags_Repeat))
    ++arrowPresses;
  record("arrow");
  ImGui::SameLine();
  ImGui::Text("arrow %d", arrowPresses);
  ImGui::PushItemWidth(160.0f);
  ImGui::ColorPicker3("Picker3", picker3, ImGuiColorEditFlags_NoSidePreview | ImGuiColorEditFlags_RGB);
  record("picker3");
  ImGui::PopItemWidth();
  ImVec2 dropAt = ImGui::GetCursorScreenPos();
  ImRect dropRect(dropAt, ImVec2(dropAt.x + 160.0f, dropAt.y + 30.0f));
  window->DrawList->AddRect(dropRect.Min, dropRect.Max, IM_COL32(200, 200, 0, 255));
  ImGui::Dummy(ImVec2(160.0f, 30.0f));
  setTarget("custom drop", dropRect.Min, dropRect.Max, true);
  if (ImGui::BeginDragDropTargetCustom(dropRect, window->GetID("custom drop")))
  {
    bool accepting = ImGui::IsDragDropPayloadBeingAccepted();
    if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("HARNESS", ImGuiDragDropFlags_AcceptBeforeDelivery))
    {
      if (payload->IsDelivery())
        customDropped = *(const int*)payload->Data;
      ImGui::SetTooltip("Accepting %d, %d", *(const int*)payload->Data, accepting);
    }
    ImGui::EndDragDropTarget();
  }
  ImGui::SameLine();
  ImGui::Text("custom dropped %d", customDropped);

  // the last item's closest point, a color from 32 bits and one pushed as 32 bits
  ImVec2 point = ImGui::CalcItemRectClosestPoint(ImGui::GetIO().MousePos, true, -2.0f);
  ImVec4 color = ImGui::ColorConvertU32ToFloat4(IM_COL32(10, 20, 30, 40));
  ImGui::PushStyleColor(ImGuiCol_Text, IM_COL32(255, 128, 0, 255));
  ImGui::Text("closest %.9g %.9g, color %.9g %.9g %.9g %.9g", point.x, point.y, color.x, color.y, color.z, color.w);
  ImGui::PopStyleColor();

  // two columns, the first set to a width
  ImGui::Columns(2, "api columns", true);
  if (frame == 10)
    ImGui::SetColumnWidth(0, 150.0f);
  ImGui::Text("left");
  ImGui::NextColumn();
  ImGui::Text("right, %d columns", ImGui::GetColumnsCount());
  ImGui::NextColumn();
  ImGui::Columns(1);

  // a child scrolled by the frame, rectangles' visibility and the style scaled
  ImGui::BeginChild("api scroll", ImVec2(220.0f, 60.0f), true);
  ImGui::SetScrollY((float)(frame % 30));
  for (int i = 0; i < 10; ++i)
    ImGui::Text("scrolled line %d", i);
  ImGui::EndChild();
  ImGuiStyle scaled = ImGui::GetStyle();
  scaled.ScaleAllSizes(1.5f);
  ImGui::Text("visible %d %d, scaled padding %.9g %.9g, rounding %.9g, scrollbar %.9g, tessellation %.9g", ImGui::IsRectVisible(ImVec2(10.0f, 10.0f)),
              ImGui::IsRectVisible(ImVec2(-100.0f, -100.0f), ImVec2(-90.0f, -90.0f)), scaled.WindowPadding.x, scaled.WindowPadding.y,
              scaled.WindowRounding, scaled.ScrollbarSize, ImGui::GetDrawListSharedData()->CurveTessellationTol);

  // a context menu on the void (a right click where no window is)
  bool voidOpen = ImGui::IsPopupOpen("void menu");
  if (ImGui::BeginPopupContextVoid("void menu"))
  {
    ImVec2 opened = ImGui::GetMousePosOnOpeningCurrentPopup();
    ImGui::Text("Opened at %.9g %.9g, open before %d", opened.x, opened.y, voidOpen);
    if (ImGui::Selectable("Void choice"))
      voidChoice = frame;
    record("void choice");
    if (ImGui::Selectable("Close by its ID", false, ImGuiSelectableFlags_DontClosePopups))
      ImGui::ClosePopup(window->GetID("void menu"));
    record("void close");
    ImGui::EndPopup();
  }
  ImGui::Text("void choice %d", voidChoice);

  // the overlay draw list, over every window
  ImGui::GetOverlayDrawList()->AddCircle(ImVec2(1300.0f, 1980.0f), 12.0f + (float)(frame % 10), IM_COL32(255, 255, 0, 160), 10, 2.0f);

  // logging, to stdout and to a file
  if (frame == 70)
  {
    ImGui::LogToTTY();
    ImGui::Text("logged to stdout");
    ImGui::LogText(" and a log only text %d", frame);
    ImGui::LogFinish();
  }
  if (frame == 72)
  {
    ImGui::LogToFile(2, "imgui-harness-log.txt");
    ImGui::Text("logged to a file");
    if (ImGui::TreeNode("logged node"))
    {
      ImGui::Text("depth one");
      ImGui::TreePop();
    }
    ImGui::LogFinish();
    printLog("imgui-harness-log.txt");
  }
  // a storage of the harness's own for a tree node, and the window's back (last: the node opens and closes by the
  // frame, and what is below it would move)
  ImGuiStorage* windowStorage = ImGui::GetStateStorage();
  ImGui::SetStateStorage(&apiStorage);
  ImGui::SetNextTreeNodeOpen(frame % 40 < 20, ImGuiCond_Always);
  if (ImGui::TreeNodeEx("Own storage", ImGuiTreeNodeFlags_Framed))
  {
    ImGui::Text("open in a storage of the harness");
    ImGui::TreePop();
  }
  ImGui::SetStateStorage(windowStorage);
  ImGui::End();
}

static void allWindows(int frame)
{
  widgetsWindow();
  canvasWindow(frame);
  layoutWindows(frame);
  apiWindow(frame);
  if (demoOpen)
  {
    ImGui::SetNextWindowPos(ImVec2(440.0f, 30.0f), ImGuiCond_FirstUseEver);
    ImGui::ShowDemoWindow(&demoOpen);
  }
  if (metricsOpen)
  {
    ImGui::SetNextWindowPos(ImVec2(1000.0f, 420.0f), ImGuiCond_FirstUseEver);
    ImGui::ShowMetricsWindow(&metricsOpen);
  }
  if (styleOpen)
  {
    ImGui::SetNextWindowPos(ImVec2(1000.0f, 30.0f), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(300.0f, 380.0f), ImGuiCond_FirstUseEver);
    if (ImGui::Begin("Style editor", &styleOpen))
      ImGui::ShowStyleEditor();
    ImGui::End();
  }
}

// The demo window's headers and tree nodes open, those of two levels: their storage set as a click would.
static const char* demoLabels[] = {
  "Help", "Window options", "Widgets", "Layout", "Popups & Modal windows", "Columns", "Filtering", "Inputs & Focus", "Header",
  "Header with a close button", "Category A", "Category B", "Category C", "Advanced, with Selectable nodes", "Atlas texture",
  "Basic Horizontal Layout", "Basic trees", "Basic", "Bonjour", "Borders", "Bullets", "Capture/Logging", "Child regions", "Clipping",
  "Collapsing Headers", "Color/Picker Widgets", "Colored Text", "Colors", "Context menus", "Dragging", "Filtered Text Input",
  "Focus from code", "Focused & Hovered Test", "Fonts", "Glyphs", "Grid", "Groups", "Hello", "Horizontal Scrolling", "Images",
  "In columns", "Keyboard & Mouse State", "Menus inside a regular window", "Mixed items", "Modals", "Mouse cursors",
  "Multi-component Widgets", "Multi-line Text Input", "Node##1", "Node##2", "Object", "Plots widgets", "Popups", "Range Widgets",
  "Rendering more text into the same block", "Rendering", "Scrolling", "Selectables", "Settings", "Style", "Tabbing",
  "Text Baseline Alignment", "Text", "Tree within single cell", "Trees", "UTF-8 Text", "Vertical Scrolling", "Vertical Sliders",
  "Widgets Width", "Word Wrapping", "Word-wrapping"};

static void openDemoNodes()
{
  ImGuiWindow* demo = ImGui::FindWindowByName("ImGui Demo");
  if (!demo)
  {
    printf("no demo window\n");
    return;
  }
  int count = (int)(sizeof(demoLabels) / sizeof(demoLabels[0]));
  for (int i = 0; i < count; ++i)
  {
    ImGuiID first = ImHash(demoLabels[i], 0, demo->ID);
    demo->StateStorage.SetInt(first, 1);
    for (int j = 0; j < count; ++j)
      demo->StateStorage.SetInt(ImHash(demoLabels[j], 0, first), 1);
    for (intptr_t k = 0; k < 5; ++k)
    {
      void* pointer = (void*)k;
      demo->StateStorage.SetInt(ImHash(&pointer, sizeof(pointer), first), 1);
    }
  }
}

// The input of one frame: the mouse, its buttons, the wheel, the keys and the characters typed.
struct Input
{
  ImVec2 mouse;
  bool down[3];
  float wheel;
  int key;
  bool ctrl, shift;
  const char* text;
};

static void apply(const Input& input)
{
  ImGuiIO& io = ImGui::GetIO();
  io.MousePos = input.mouse;
  for (int b = 0; b < 3; ++b)
    io.MouseDown[b] = input.down[b];
  io.MouseWheel = input.wheel;
  memset(io.KeysDown, 0, sizeof(io.KeysDown));
  if (input.key != KeyNone)
    io.KeysDown[input.key] = true;
  io.KeyCtrl = input.ctrl;
  io.KeyShift = input.shift;
  io.KeyAlt = false;
  io.KeySuper = false;
  if (input.text)
    io.AddInputCharactersUTF8(input.text);
}

// A step of the script: what it does (c click, r right click, 2 double click, its second press dx, dy from the first,
// l a long press, g drag by dx, dy, d drag to the centre of the target named by text, h hover, t type text, k a key
// with its modifiers, w the wheel, m move to x, y), and to which target.
struct Step
{
  char what;
  const char* target;
  float fx, fy; // where on the target (0.5, 0.5: its centre)
  float dx, dy;
  const char* text;
  int key;
  bool ctrl, shift;
};

static const Step script[] = {
  {'h', "button", 0.5f, 0.5f, 0, 0, NULL, 0, false, false},
  {'c', "button", 0.5f, 0.5f, 0, 0, NULL, 0, false, false},
  {'c', "small", 0.5f, 0.5f, 0, 0, NULL, 0, false, false},
  {'l', "repeat", 0.5f, 0.5f, 0, 0, NULL, 0, false, false},
  {'c', "check", 0.1f, 0.5f, 0, 0, NULL, 0, false, false},
  {'c', "flags", 0.1f, 0.5f, 0, 0, NULL, 0, false, false},
  {'c', "radio one", 0.1f, 0.5f, 0, 0, NULL, 0, false, false},
  {'c', "radio three", 0.1f, 0.5f, 0, 0, NULL, 0, false, false},
  {'c', "name", 0.3f, 0.5f, 0, 0, NULL, 0, false, false},
  {'k', NULL, 0, 0, 0, 0, NULL, KeyEnd, false, false},
  {'t', NULL, 0, 0, 0, 0, " converts,imgui", 0, false, false},
  {'k', NULL, 0, 0, 0, 0, NULL, KeyLeft, true, false},
  {'k', NULL, 0, 0, 0, 0, NULL, KeyLeft, true, true},
  {'k', NULL, 0, 0, 0, 0, NULL, KeyC, true, false},
  {'k', NULL, 0, 0, 0, 0, NULL, KeyHome, false, false},
  {'k', NULL, 0, 0, 0, 0, NULL, KeyV, true, false},
  {'k', NULL, 0, 0, 0, 0, NULL, KeyRight, false, true},
  {'k', NULL, 0, 0, 0, 0, NULL, KeyRight, false, true},
  {'k', NULL, 0, 0, 0, 0, NULL, KeyX, true, false},
  {'k', NULL, 0, 0, 0, 0, NULL, KeyBackspace, false, false},
  {'k', NULL, 0, 0, 0, 0, NULL, KeyDelete, false, false},
  {'k', NULL, 0, 0, 0, 0, NULL, KeyZ, true, false},
  {'k', NULL, 0, 0, 0, 0, NULL, KeyZ, true, false},
  {'k', NULL, 0, 0, 0, 0, NULL, KeyY, true, false},
  {'k', NULL, 0, 0, 0, 0, NULL, KeyA, true, false},
  {'t', NULL, 0, 0, 0, 0, "replaced", 0, false, false},
  {'k', NULL, 0, 0, 0, 0, NULL, KeyZ, true, false},
  {'k', NULL, 0, 0, 0, 0, NULL, KeyZ, true, false},
  {'k', NULL, 0, 0, 0, 0, NULL, KeyZ, true, false},
  {'k', NULL, 0, 0, 0, 0, NULL, KeyEnter, false, false},
  {'c', "hex", 0.5f, 0.5f, 0, 0, NULL, 0, false, false},
  {'t', NULL, 0, 0, 0, 0, "c0ffee-zz", 0, false, false},
  {'k', NULL, 0, 0, 0, 0, NULL, KeyTab, false, false},
  {'t', NULL, 0, 0, 0, 0, "pass word", 0, false, false},
  {'k', NULL, 0, 0, 0, 0, NULL, KeyA, true, false},
  {'k', NULL, 0, 0, 0, 0, NULL, KeyC, true, false},
  {'c', "callback", 0.5f, 0.5f, 0, 0, NULL, 0, false, false},
  {'t', NULL, 0, 0, 0, 0, "abcxyz", 0, false, false},
  {'k', NULL, 0, 0, 0, 0, NULL, KeyTab, false, false},
  {'k', NULL, 0, 0, 0, 0, NULL, KeyUp, false, false},
  {'k', NULL, 0, 0, 0, 0, NULL, KeyDown, false, false},
  {'t', NULL, 0, 0, 0, 0, "a long text past the callback's limit of twenty", 0, false, false},
  {'c', "notes", 0.5f, 0.3f, 0, 0, NULL, 0, false, false},
  {'k', NULL, 0, 0, 0, 0, NULL, KeyDown, false, false},
  {'k', NULL, 0, 0, 0, 0, NULL, KeyEnd, false, false},
  {'k', NULL, 0, 0, 0, 0, NULL, KeyEnter, false, false},
  {'t', NULL, 0, 0, 0, 0, "\tnew line\xc3\xa9\xe2\x82\xac", 0, false, false},
  {'k', NULL, 0, 0, 0, 0, NULL, KeyUp, false, true},
  {'k', NULL, 0, 0, 0, 0, NULL, KeyPageDown, false, false},
  {'k', NULL, 0, 0, 0, 0, NULL, KeyPageUp, false, true},
  {'k', NULL, 0, 0, 0, 0, NULL, KeyHome, true, false},
  {'k', NULL, 0, 0, 0, 0, NULL, KeyRight, true, true},
  {'k', NULL, 0, 0, 0, 0, NULL, KeyEnd, true, false},
  {'w', "notes", 0.5f, 0.5f, 0, -2.0f, NULL, 0, false, false},
  {'2', "notes", 0.3f, 0.4f, 0, 0, NULL, 0, false, false},
  {'g', "notes", 0.1f, 0.2f, 120.0f, 30.0f, NULL, 0, false, false},
  {'k', NULL, 0, 0, 0, 0, NULL, KeyX, true, false},
  {'k', NULL, 0, 0, 0, 0, NULL, KeyEscape, false, false},
  {'c', "readonly", 0.5f, 0.5f, 0, 0, NULL, 0, false, false},
  {'k', NULL, 0, 0, 0, 0, NULL, KeyC, true, false},
  {'c', "float", 0.95f, 0.5f, 0, 0, NULL, 0, false, false},
  {'c', "float", 0.85f, 0.5f, 0, 0, NULL, 0, false, false},
  {'c', "float", 0.3f, 0.5f, 0, 0, NULL, 0, false, false},
  {'k', NULL, 0, 0, 0, 0, NULL, KeyA, true, false},
  {'t', NULL, 0, 0, 0, 0, "3.14159", 0, false, false},
  {'k', NULL, 0, 0, 0, 0, NULL, KeyEnter, false, false},
  {'c', "int", 0.3f, 0.5f, 0, 0, NULL, 0, false, false},
  {'k', NULL, 0, 0, 0, 0, NULL, KeyBackspace, false, false},
  {'t', NULL, 0, 0, 0, 0, "7*", 0, false, false},
  {'k', NULL, 0, 0, 0, 0, NULL, KeyEnter, false, false},
  {'g', "slider", 0.2f, 0.5f, 60.0f, 0, NULL, 0, false, false},
  {'c', "slider", 0.3f, 0.5f, 0, 0, NULL, 0, true, false},
  {'t', NULL, 0, 0, 0, 0, "0.875", 0, false, false},
  {'k', NULL, 0, 0, 0, 0, NULL, KeyEnter, false, false},
  {'g', "slider int", 0.5f, 0.5f, -40.0f, 0, NULL, 0, false, false},
  {'g', "angle", 0.4f, 0.5f, 25.0f, 0, NULL, 0, false, false},
  {'g', "power", 0.1f, 0.5f, 80.0f, 0, NULL, 0, false, false},
  {'c', "power both", 0.2f, 0.5f, 0, 0, NULL, 0, false, false},
  {'g', "power both", 0.3f, 0.5f, 120.0f, 0, NULL, 0, false, false},
  {'g', "drag", 0.5f, 0.5f, 33.0f, 0, NULL, 0, false, false},
  {'g', "drag", 0.5f, 0.5f, -50.0f, 0, NULL, 0, false, true},
  {'2', "drag int", 0.5f, 0.5f, 0, 0, NULL, 0, false, false},
  {'t', NULL, 0, 0, 0, 0, "77", 0, false, false},
  {'k', NULL, 0, 0, 0, 0, NULL, KeyEnter, false, false},
  {'g', "range", 0.2f, 0.5f, 20.0f, 0, NULL, 0, false, false},
  {'g', "range", 0.6f, 0.5f, -15.0f, 0, NULL, 0, false, false},
  {'g', "vertical", 0.5f, 0.8f, 0, -40.0f, NULL, 0, false, false},
  {'c', "color", 0.1f, 0.5f, 0, 0, NULL, 0, true, false},
  {'k', NULL, 0, 0, 0, 0, NULL, KeyA, true, false},
  {'t', NULL, 0, 0, 0, 0, "128", 0, false, false},
  {'k', NULL, 0, 0, 0, 0, NULL, KeyTab, false, false},
  {'t', NULL, 0, 0, 0, 0, "64", 0, false, false},
  {'k', NULL, 0, 0, 0, 0, NULL, KeyEnter, false, false},
  {'c', "hex color", 0.3f, 0.5f, 0, 0, NULL, 0, false, false},
  {'k', NULL, 0, 0, 0, 0, NULL, KeyA, true, false},
  {'t', NULL, 0, 0, 0, 0, "12ab34", 0, false, false},
  {'k', NULL, 0, 0, 0, 0, NULL, KeyEnter, false, false},
  {'g', "color4", 0.3f, 0.5f, 30.0f, 0, NULL, 0, false, false},
  {'c', "swatch", 0.5f, 0.5f, 0, 0, NULL, 0, false, false},
  {'g', "picker", 0.3f, 0.3f, 20.0f, 25.0f, NULL, 0, false, false},
  {'g', "picker", 0.5f, 0.05f, 30.0f, 0.0f, NULL, 0, false, false},
  {'r', "color", 0.95f, 0.5f, 0, 0, NULL, 0, false, false},
  {'m', NULL, 0, 0, 5.0f, 5.0f, NULL, 0, false, false},
  {'c', NULL, 0, 0, 0, 0, NULL, 0, false, false},
  {'c', "combo", 0.5f, 0.5f, 0, 0, NULL, 0, false, false},
  {'w', "combo", 0.5f, 3.0f, 0, -1.0f, NULL, 0, false, false},
  {'c', "combo", 0.5f, 4.5f, 0, 0, NULL, 0, false, false},
  {'c', "zero combo", 0.5f, 0.5f, 0, 0, NULL, 0, false, false},
  {'c', "zero combo", 0.5f, 3.5f, 0, 0, NULL, 0, false, false},
  {'c', "custom combo", 0.5f, 0.5f, 0, 0, NULL, 0, false, false},
  {'c', "custom combo", 0.5f, 2.5f, 0, 0, NULL, 0, false, false},
  {'c', "list", 0.3f, 0.6f, 0, 0, NULL, 0, false, false},
  {'w', "list", 0.3f, 0.5f, 0, -1.0f, NULL, 0, false, false},
  {'c', "selectable 0", 0.5f, 0.5f, 0, 0, NULL, 0, false, false},
  {'2', "selectable 2", 0.5f, 0.5f, 0, 0, NULL, 0, false, false},
  {'2', "selectable 3", 0.3f, 0.5f, 4.0f, 0.0f, NULL, 0, false, false},
  {'c', "tree", 0.1f, 0.5f, 0, 0, NULL, 0, false, false},
  {'c', "tree", 0.2f, 1.5f, 0, 0, NULL, 0, false, false},
  {'c', "header", 0.3f, 0.5f, 0, 0, NULL, 0, false, false},
  {'h', "lines", 0.3f, 0.5f, 0, 0, NULL, 0, false, false},
  {'h', "histogram", 0.7f, 0.5f, 0, 0, NULL, 0, false, false},
  {'c', "open popup", 0.5f, 0.5f, 0, 0, NULL, 0, false, false},
  {'c', "choice 1", 0.5f, 0.5f, 0, 0, NULL, 0, false, false},
  {'r', "context text", 0.5f, 0.5f, 0, 0, NULL, 0, false, false},
  {'c', "reset choice", 0.5f, 0.5f, 0, 0, NULL, 0, false, false},
  {'c', "open modal", 0.5f, 0.5f, 0, 0, NULL, 0, false, false},
  {'c', "button", 0.5f, 0.5f, 0, 0, NULL, 0, false, false},
  {'c', "close modal", 0.5f, 0.5f, 0, 0, NULL, 0, false, false},
  {'g', "drag source", 0.5f, 0.5f, 90.0f, 0.0f, NULL, 0, false, false},
  {'c', "focus name", 0.5f, 0.5f, 0, 0, NULL, 0, false, false},
  {'t', NULL, 0, 0, 0, 0, "!", 0, false, false},
  {'c', "log", 0.5f, 0.5f, 0, 0, NULL, 0, false, false},
  {'c', "filter", 0.5f, 0.5f, 0, 0, NULL, 0, false, false},
  {'t', NULL, 0, 0, 0, 0, "-ban,an", 0, false, false},
  {'k', NULL, 0, 0, 0, 0, NULL, KeyEnter, false, false},
  {'c', "scroll to", 0.5f, 0.5f, 0, 0, NULL, 0, false, false},
  {'w', "child", 0.5f, 0.5f, 0, -3.0f, NULL, 0, false, false},
  {'w', "child", 0.5f, 0.5f, 0, 1.0f, NULL, 0, true, false},
  {'g', "child scroll y", 0.5f, 0.3f, 0, 40.0f, NULL, 0, false, false},
  {'g', "child scroll x", 0.05f, 0.5f, 50.0f, 0, NULL, 0, false, false},
  {'c', "child scroll y", 0.5f, 0.9f, 0, 0, NULL, 0, false, false},
  {'w', "clipped", 0.5f, 0.5f, 0, -30.0f, NULL, 0, false, false},
  {'g', "clipped scroll y", 0.5f, 0.02f, 0, 50.0f, NULL, 0, false, false},
  {'g', "column", 0.5f, 0.5f, 40.0f, 0, NULL, 0, false, false},
  {'c', "image button", 0.5f, 0.5f, 0, 0, NULL, 0, false, false},
  {'c', "style selector", 0.5f, 0.5f, 0, 0, NULL, 0, false, false},
  {'c', "style selector", 0.5f, 2.5f, 0, 0, NULL, 0, false, false},
  {'c', "font selector", 0.5f, 0.5f, 0, 0, NULL, 0, false, false},
  {'c', "font selector", 0.5f, 2.5f, 0, 0, NULL, 0, false, false},
  {'c', "menu file", 0.5f, 0.5f, 0, 0, NULL, 0, false, false},
  {'c', "item toggle", 0.5f, 0.5f, 0, 0, NULL, 0, false, false},
  {'c', "menu file", 0.5f, 0.5f, 0, 0, NULL, 0, false, false},
  {'h', "menu more", 0.5f, 0.5f, 0, 0, NULL, 0, false, false},
  {'c', "item deep", 0.5f, 0.5f, 0, 0, NULL, 0, false, false},
  {'c', "main menu", 0.5f, 0.5f, 0, 0, NULL, 0, false, false},
  {'c', "main demo", 0.5f, 0.5f, 0, 0, NULL, 0, false, false},
  {'c', "main menu", 0.5f, 0.5f, 0, 0, NULL, 0, false, false},
  {'c', "main demo", 0.5f, 0.5f, 0, 0, NULL, 0, false, false},
  {'g', "splitter", 0.5f, 0.5f, 0, 25.0f, NULL, 0, false, false},
  {'c', "arrow", 0.5f, 0.5f, 0, 0, NULL, 0, false, false},
  {'l', "arrow", 0.5f, 0.5f, 0, 0, NULL, 0, false, false},
  {'g', "picker3", 0.3f, 0.4f, 20.0f, 15.0f, NULL, 0, false, false},
  {'d', "drag source", 0.5f, 0.5f, 0, 0, "custom drop", 0, false, false},
  {'c', "formatted", 0.3f, 0.5f, 0, 0, NULL, 0, false, false},
  {'c', "pointed", 0.3f, 0.5f, 0, 0, NULL, 0, false, false},
  {'c', "tree ex", 0.5f, 0.5f, 0, 0, NULL, 0, false, false},
  {'2', "tree ex", 0.5f, 0.5f, 0, 0, NULL, 0, false, false},
  {'c', "tree ex", 0.02f, 0.5f, 0, 0, NULL, 0, false, false},
  {'m', NULL, 0, 0, 1300.0f, 1900.0f, NULL, 0, false, false},
  {'r', NULL, 0, 0, 0, 0, NULL, 0, false, false},
  {'c', "void choice", 0.5f, 0.5f, 0, 0, NULL, 0, false, false},
  {'m', NULL, 0, 0, 1310.0f, 1910.0f, NULL, 0, false, false},
  {'r', NULL, 0, 0, 0, 0, NULL, 0, false, false},
  {'c', "void close", 0.5f, 0.5f, 0, 0, NULL, 0, false, false},
  {'g', "square", 0.99f, 0.99f, 70.0f, 30.0f, NULL, 0, false, false},
  {'g', "window", 0.5f, 0.004f, 30.0f, 20.0f, NULL, 0, false, false},
  {'g', "window", 0.995f, 0.995f, -40.0f, -60.0f, NULL, 0, false, false},
  {'2', "canvas", 0.5f, 0.02f, 0, 0, NULL, 0, false, false},
  {'2', "canvas", 0.5f, 0.02f, 0, 0, NULL, 0, false, false},
  {'c', "header", 0.98f, 0.5f, 0, 0, NULL, 0, false, false},
};

// The script's steps, played one after another: each takes some frames.
struct Player
{
  int step = 0;
  int frame = 0; // within the step
  ImVec2 origin;  // where the step started
  ImVec2 destination; // where a drag to a target ends
  ImVec2 mouse = ImVec2(-FLT_MAX, -FLT_MAX);
};
static Player player;

// The next frame's input from the script; false when it is done.
static bool scriptInput(Input* input)
{
  int count = (int)(sizeof(script) / sizeof(script[0]));
  memset(input, 0, sizeof(*input));
  while (player.step < count)
  {
    const Step& step = script[player.step];
    // (where a step starts is where its target was then: a drag that moves a window moves its targets too)
    if (player.frame == 0)
    {
      ImVec2 at = player.mouse;
      if (step.target && !pointOf(step.target, step.fx, step.fy, &at))
      {
        printf("step %d: no target %s\n", player.step, step.target);
        ++player.step;
        continue;
      }
      if (step.what == 'm')
        at = ImVec2(step.dx, step.dy);
      if (step.what == 'd' && !pointOf(step.text, 0.5f, 0.5f, &player.destination))
      {
        printf("step %d: no target %s\n", player.step, step.text);
        ++player.step;
        continue;
      }
      player.origin = at;
      ImGuiWindow* harness = ImGui::FindWindowByName("Harness");
      printf("step %d: %c %s at %.9g %.9g, the harness at %.9g %.9g\n", player.step, step.what, step.target ? step.target : "-", at.x, at.y,
             harness ? harness->Pos.x : 0.0f, harness ? harness->Pos.y : 0.0f);
    }
    ImVec2 at = player.origin;
    int f = player.frame++;
    int frames = 3;
    input->mouse = at;
    input->ctrl = step.ctrl;
    input->shift = step.shift;
    switch (step.what)
    {
      case 'c':
        input->down[0] = f == 1;
        break;
      case 'r':
        input->down[1] = f == 1;
        break;
      case '2':
        // (the second press dx, dy from the first: within MouseDoubleClickMaxDist, 6, still a double click)
        frames = 5;
        input->down[0] = f == 1 || f == 3;
        if (f >= 2)
          input->mouse = ImVec2(at.x + step.dx, at.y + step.dy);
        break;
      case 'l':
        frames = 40;
        input->down[0] = f >= 1 && f <= 37;
        break;
      case 'g':
        frames = 9;
        input->down[0] = f >= 1 && f <= 7;
        if (f >= 2)
        {
          float part = (float)(f < 7 ? f - 1 : 6) / 6.0f;
          input->mouse = ImVec2(at.x + step.dx * part, at.y + step.dy * part);
        }
        break;
      case 'd':
        frames = 12;
        input->down[0] = f >= 1 && f <= 10;
        if (f >= 2)
        {
          float part = (float)(f < 10 ? f - 1 : 9) / 9.0f;
          input->mouse = ImVec2(at.x + (player.destination.x - at.x) * part, at.y + (player.destination.y - at.y) * part);
        }
        break;
      case 'h':
        frames = 40;
        break;
      case 't':
      {
        if (!step.text)
          break;
        // one character a frame (a UTF-8 sequence whole)
        const unsigned char* text = (const unsigned char*)step.text;
        int offset = 0, index = 0;
        while (text[offset] && index < f)
        {
          ++offset;
          while ((text[offset] & 0xC0) == 0x80)
            ++offset;
          ++index;
        }
        if (!text[offset])
        {
          frames = f;
          break;
        }
        int length = 1;
        while ((text[offset + length] & 0xC0) == 0x80)
          ++length;
        static char one[8];
        memcpy(one, text + offset, length);
        one[length] = 0;
        input->text = one;
        frames = f + 2;
        break;
      }
      case 'k':
        frames = 2;
        input->key = f == 0 ? step.key : KeyNone;
        break;
      case 'w':
        input->wheel = f == 1 ? step.dy : 0.0f;
        break;
      case 'm':
        frames = 2;
        break;
    }
    if (f >= frames)
    {
      ++player.step;
      player.frame = 0;
      continue;
    }
    player.mouse = input->mouse;
    return true;
  }
  return false;
}

// A frame's draw data, hashed: each list's vertices and indices and its commands (counts, clip rectangles, textures).
static void report(int frame, const char* phase)
{
  ImDrawData* data = ImGui::GetDrawData();
  ImGuiIO& io = ImGui::GetIO();
  ImGuiContext& g = *GImGui;
  uint64_t hash = hashStart;
  int commands = 0;
  for (int l = 0; l < data->CmdListsCount; ++l)
  {
    const ImDrawList* list = data->CmdLists[l];
    hash = hashBytes(hash, list->VtxBuffer.Data, (size_t)list->VtxBuffer.Size * sizeof(ImDrawVert));
    hash = hashBytes(hash, list->IdxBuffer.Data, (size_t)list->IdxBuffer.Size * sizeof(ImDrawIdx));
    for (int c = 0; c < list->CmdBuffer.Size; ++c)
    {
      const ImDrawCmd& command = list->CmdBuffer[c];
      hash = hashU32(hash, command.ElemCount);
      hash = hashFloat(hashFloat(hashFloat(hashFloat(hash, command.ClipRect.x), command.ClipRect.y), command.ClipRect.z), command.ClipRect.w);
      hash = hashU32(hash, (uint32_t)(intptr_t)command.TextureId);
      hash = hashU32(hash, command.UserCallback != NULL);
      ++commands;
    }
  }
  printf("%s %d: %d lists, %d commands, %d vertices, %d indices, draw %016llx, %d allocs, %d windows, capture %d%d%d, cursor %d, "
         "hovered %d active %d, ime %d %d\n",
         phase, frame, data->CmdListsCount, commands, data->TotalVtxCount, data->TotalIdxCount, (unsigned long long)hash, io.MetricsAllocs,
         io.MetricsActiveWindows, io.WantCaptureMouse, io.WantCaptureKeyboard, io.WantTextInput, ImGui::GetMouseCursor(), g.HoveredId != 0,
         g.ActiveId != 0, imeX, imeY);
  if (frame % 50 != 0)
    return;
  // (now and then the draw data as a renderer without indices takes it, its clip rectangles scaled)
  data->DeIndexAllBuffers();
  data->ScaleClipRects(ImVec2(2.0f, 0.5f));
  uint64_t flat = hashStart;
  for (int l = 0; l < data->CmdListsCount; ++l)
  {
    const ImDrawList* list = data->CmdLists[l];
    flat = hashBytes(flat, list->VtxBuffer.Data, (size_t)list->VtxBuffer.Size * sizeof(ImDrawVert));
    flat = hashU32(flat, (uint32_t)list->IdxBuffer.Size);
    for (int c = 0; c < list->CmdBuffer.Size; ++c)
      flat = hashFloat(hashFloat(hashFloat(hashFloat(flat, list->CmdBuffer[c].ClipRect.x), list->CmdBuffer[c].ClipRect.y),
                                 list->CmdBuffer[c].ClipRect.z),
                       list->CmdBuffer[c].ClipRect.w);
  }
  printf("%s %d: de-indexed, %d vertices %016llx\n", phase, frame, data->TotalVtxCount, (unsigned long long)flat);
}

static void state()
{
  printf("state: presses %d, checked %d, flags %u, radio %d, menu %d %d, popup %d, modal %d, dropped %d, callbacks %d\n", pressCount, checked,
         flagBits, radio, menuChoice, menuToggle, popupChoice, modalCount, dropped, callbackCalls);
  printf("state: name '%s', hex '%s', password '%s', callback '%s', read only '%s'\n", nameText, hexText, passwordText, callbackText,
         readOnlyText);
  printf("state: notes '%s'\n", multilineText);
  printf("state: float %.9g, int %d, float3 %.9g %.9g %.9g, int2 %d %d\n", floatValue, intValue, float3[0], float3[1], float3[2], int2[0],
         int2[1]);
  printf("state: slider %.9g, slider int %d, angle %.9g, vertical %.9g, power %.9g, drag %.9g, drag int %d, range %.9g %.9g\n", sliderValue,
         sliderInt, angle, vertical, powerValue, dragValue, dragInt, rangeMin, rangeMax);
  printf("state: power both %.9g, hex color %.9g %.9g %.9g\n", powerBoth, hexColor[0], hexColor[1], hexColor[2]);
  printf("state: color %.9g %.9g %.9g, color4 %.9g %.9g %.9g %.9g, picker %.9g %.9g %.9g %.9g\n", color3[0], color3[1], color3[2], color4[0],
         color4[1], color4[2], color4[3], pickerColor[0], pickerColor[1], pickerColor[2], pickerColor[3]);
  printf("state: combo %d %d %d, list %d, selected %d%d%d%d, header %d, demo %d, style %d, metrics %d\n", comboItem, zeroComboItem,
         customCombo, listItem, selected[0], selected[1], selected[2], selected[3], headerOpen, demoOpen, styleOpen, metricsOpen);
  printf("state: split %.9g %.9g, arrow %d, void %d, custom drop %d, picker3 %.9g %.9g %.9g\n", splitTop, splitBottom, arrowPresses, voidChoice,
         customDropped, picker3[0], picker3[1], picker3[2]);
  printf("state: clipboard '%s'\n", clipboard);
  ImGuiStyle& style = ImGui::GetStyle();
  uint64_t colors = hashBytes(hashStart, style.Colors, sizeof(style.Colors));
  printf("state: style alpha %.9g, window padding %.9g %.9g, rounding %.9g, colors %016llx\n", style.Alpha, style.WindowPadding.x,
         style.WindowPadding.y, style.WindowRounding, (unsigned long long)colors);
}

// The example windows the demo's menus open (and its own style editor and about window).
static bool exampleWindow(const ImGuiWindow* window)
{
  return strncmp(window->Name, "Example: ", 9) == 0 || strncmp(window->Name, "Same title as another window", 28) == 0 ||
         strstr(window->Name, "###AnimatedTitle") != NULL || strcmp(window->Name, "Style Editor") == 0 ||
         strcmp(window->Name, "About Dear ImGui") == 0;
}

// The window under a point, as 1.53's FindHoveredWindow finds it.
static ImGuiWindow* windowAt(ImVec2 point)
{
  ImGuiContext& g = *GImGui;
  for (int i = g.Windows.Size - 1; i >= 0; --i)
  {
    ImGuiWindow* window = g.Windows[i];
    if (!window->Active || (window->Flags & ImGuiWindowFlags_NoInputs))
      continue;
    ImVec2 min = window->WindowRectClipped.Min, max = window->WindowRectClipped.Max;
    if (point.x >= min.x - g.Style.TouchExtraPadding.x && point.y >= min.y - g.Style.TouchExtraPadding.y &&
        point.x < max.x + g.Style.TouchExtraPadding.x && point.y < max.y + g.Style.TouchExtraPadding.y)
      return window;
  }
  return NULL;
}

// The window the monkey plays in for a step: the open popup most of the time (a menu, a combo, a context menu: what
// its last click opened), now and then the demo's menu bar (its Examples and Help menus open the example windows),
// an example window, else the demo window or, every 4th step, the style editor.
static ImGuiWindow* monkeyWindow(int step, bool* menuBar)
{
  ImGuiContext& g = *GImGui;
  *menuBar = false;
  if (g.OpenPopupStack.Size > 0)
  {
    ImGuiWindow* popup = g.OpenPopupStack.back().Window;
    if (popup && popup->Active && below(4) != 0)
      return popup;
  }
  uint32_t r = below(100);
  ImGuiWindow* demo = ImGui::FindWindowByName("ImGui Demo");
  if (r < 12 && demo && demo->Active && !demo->Collapsed && (demo->Flags & ImGuiWindowFlags_MenuBar))
  {
    *menuBar = true;
    return demo;
  }
  if (r < 30)
  {
    int count = g.Windows.Size, start = (int)below((uint32_t)count);
    for (int i = 0; i < count; ++i)
    {
      ImGuiWindow* window = g.Windows[(start + i) % count];
      if (window->Active && !window->Collapsed && exampleWindow(window))
        return window;
    }
  }
  ImGuiWindow* window = step % 4 == 3 ? ImGui::FindWindowByName("Style editor") : demo;
  return window && window->Active && !window->Collapsed ? window : NULL;
}

// The demo window, its menus and example windows and the style editor, clicked, dragged, scrolled and typed into at
// random: false when the step is done. It never clicks into the metrics window, whose nodes would print pointers.
static bool monkeyInput(int step, Input* input, int* frames)
{
  memset(input, 0, sizeof(*input));
  static ImVec2 at;
  static int kind = 0;
  static float dx = 0.0f, dy = 0.0f;
  if (*frames == 0)
  {
    bool menuBar = false;
    ImGuiWindow* window = monkeyWindow(step, &menuBar);
    if (!window)
      return false;
    uint32_t r = below(100);
    kind = r < 55 ? 0 : r < 70 ? 1 : r < 75 ? 2 : r < 85 ? 3 : 4;
    dx = (float)below(81) - 40.0f;
    dy = (float)below(61) - 30.0f;
    for (int attempt = 0;; ++attempt)
    {
      if (menuBar)
      {
        at = ImVec2(window->Pos.x + 8.0f + (float)below(160), window->Pos.y + window->TitleBarHeight() + window->MenuBarHeight() * 0.5f);
        kind = 0;
      }
      else
      {
        float top = window->TitleBarHeight() > 4.0f ? 4.0f : 0.0f; // (the title bar now and then)
        at = ImVec2(window->Pos.x + 2.0f + (float)below((uint32_t)(window->Size.x > 4.0f ? window->Size.x - 4.0f : 1.0f)),
                    window->Pos.y + top + (float)below((uint32_t)(window->Size.y > top + 2.0f ? window->Size.y - top - 2.0f : 1.0f)));
      }
      ImGuiWindow* hit = windowAt(at);
      if (!hit || strcmp(hit->RootWindow->Name, "ImGui Metrics") != 0)
        break;
      if (attempt == 8)
      {
        kind = 3; // (only the wheel, which opens nothing)
        break;
      }
    }
    printf("monkey step %d: %d at %.9g %.9g in %s\n", step, kind, at.x, at.y, window->Name);
  }
  int f = (*frames)++;
  input->mouse = at;
  switch (kind)
  {
    case 0: // a click
      input->down[0] = f == 1;
      return f < 3;
    case 1: // a drag
      input->down[0] = f >= 1 && f <= 5;
      if (f >= 2)
        input->mouse = ImVec2(at.x + dx * (float)(f - 1) / 4.0f, at.y + dy * (float)(f - 1) / 4.0f);
      return f < 7;
    case 2: // a right click
      input->down[1] = f == 1;
      return f < 3;
    case 3: // the wheel
      input->wheel = f == 1 ? (dy < 0.0f ? -1.0f : 1.0f) : 0.0f;
      return f < 3;
    default: // typing, where a text input has the keyboard
    {
      static const char* words[] = {"kpp", "42", "-1.5", "\xc3\xa9", " ", "0x1F", "HELP", "HISTORY", "CLEAR"};
      static const int keys[] = {KeyBackspace, KeyLeft, KeyEnter, KeyTab, KeyHome, KeyDelete, KeyUp, KeyDown, KeyEnter};
      if (f == 0)
        input->text = words[below(9)];
      if (f == 2)
        input->key = keys[below(9)];
      return f < 4;
    }
  }
}

// The demo window and the style editor where they started, open and expanded.
static void restoreWindows()
{
  demoOpen = styleOpen = true;
  ImGui::SetWindowPos("ImGui Demo", ImVec2(440.0f, 30.0f));
  ImGui::SetWindowSize("ImGui Demo", ImVec2(550.0f, 680.0f));
  ImGui::SetWindowCollapsed("ImGui Demo", false);
  ImGui::SetWindowPos("Style editor", ImVec2(1000.0f, 30.0f));
  ImGui::SetWindowSize("Style editor", ImVec2(300.0f, 380.0f));
  ImGui::SetWindowCollapsed("Style editor", false);
}

static void settings()
{
  const char* iniFile = "imgui-harness.ini";
  remove(iniFile);
  ImGuiContext* original = ImGui::GetCurrentContext();
  ImGuiContext* first = ImGui::CreateContext();
  ImGui::SetCurrentContext(first);
  setUpContext(iniFile);
  for (int frame = 0; frame < 4; ++frame)
  {
    Input input;
    memset(&input, 0, sizeof(input));
    input.mouse = ImVec2(-FLT_MAX, -FLT_MAX);
    apply(input);
    ImGui::NewFrame();
    ImGui::SetNextWindowPos(ImVec2(100.0f + (float)frame * 10.0f, 50.0f), ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(222.0f, 111.0f), ImGuiCond_Always);
    ImGui::Begin("Saved");
    ImGui::Text("saved window");
    ImGui::End();
    ImGui::SetNextWindowCollapsed(true, ImGuiCond_Always);
    ImGui::Begin("Collapsed");
    ImGui::End();
    ImGui::Render();
    report(frame, "settings");
  }
  ImGui::GetIO().Fonts = NULL; // (Shutdown clears the atlas: the next context's too)
  ImGui::Shutdown();
  ImGui::DestroyContext(first);
  // (read without imgui: its allocator counts into the current context, and there is none)
  static char ini[8192];
  size_t size = 0;
  if (FILE* file = fopen(iniFile, "rb"))
  {
    size = fread(ini, 1, sizeof(ini) - 1, file);
    fclose(file);
  }
  ini[size] = 0;
  printf("settings: %d bytes\n%s", (int)size, ini);
  ImGuiContext* second = ImGui::CreateContext();
  ImGui::SetCurrentContext(second);
  setUpContext(iniFile);
  Input input;
  memset(&input, 0, sizeof(input));
  input.mouse = ImVec2(-FLT_MAX, -FLT_MAX);
  apply(input);
  ImGui::NewFrame();
  ImGui::Begin("Saved");
  ImVec2 pos = ImGui::GetWindowPos(), size2 = ImGui::GetWindowSize();
  ImGui::End();
  bool collapsed = ImGui::Begin("Collapsed");
  ImGui::End();
  ImGui::Render();
  printf("settings read: saved at %.9g %.9g, %.9g x %.9g; collapsed %d\n", pos.x, pos.y, size2.x, size2.y, !collapsed);
  ImGui::GetIO().IniFilename = NULL;
  ImGui::GetIO().Fonts = NULL;
  ImGui::Shutdown();
  ImGui::DestroyContext(second);
  ImGui::SetCurrentContext(original); // (imgui's allocator counts into a context: the atlas is freed in this one)
  remove(iniFile);
}

int main(int argc, char** argv)
{
  remove("imgui-harness-log.txt");
  if (argc > 1)
    readList(argv[1]);
  printf("dear imgui %s\n", ImGui::GetVersion());
  fontAtlases();
  setUpContext(NULL);
  buildUiAtlas();
  // the script, on the harness's windows (the demo's open beside them)
  int frame = 0;
  Input input;
  for (; frame < 2000; ++frame)
  {
    // (the first frames without input: the script's targets are where they drew)
    if (frame < 3)
    {
      memset(&input, 0, sizeof(input));
      input.mouse = ImVec2(-FLT_MAX, -FLT_MAX);
    }
    else if (!scriptInput(&input))
      break;
    apply(input);
    ImGui::NewFrame();
    allWindows(frame);
    ImGui::Render();
    report(frame, "frame");
    if (frame == 2)
    {
      openDemoNodes();
      for (int i = 0; i < targetCount; ++i)
        printf("target %s: %.9g %.9g to %.9g %.9g%s\n", targets[i].name, targets[i].min.x, targets[i].min.y, targets[i].max.x, targets[i].max.y,
               targets[i].visible ? "" : ", out of sight");
    }
  }
  printf("script: %d frames\n", frame);
  for (int i = 0; i < targetCount; ++i)
    printf("target %s: %.9g %.9g to %.9g %.9g%s\n", targets[i].name, targets[i].min.x, targets[i].min.y, targets[i].max.x, targets[i].max.y,
           targets[i].visible ? "" : ", out of sight");
  state();
  // the monkey, on the demo, its example windows and the style editor
  openDemoNodes();
  int frames = 0;
  for (int step = 0; step < 500; ++step)
  {
    frames = 0;
    for (;;)
    {
      if (!monkeyInput(step, &input, &frames))
        break;
      apply(input);
      ImGui::NewFrame();
      if (step % 50 == 0 && frames == 1)
        restoreWindows();
      allWindows(frame);
      ImGui::Render();
      report(frame, "monkey");
      ++frame;
    }
    if (frames == 0)
    {
      // (the window it aims at is closed or collapsed: shown again)
      printf("monkey step %d: no window\n", step);
      memset(&input, 0, sizeof(input));
      input.mouse = ImVec2(-FLT_MAX, -FLT_MAX);
      apply(input);
      ImGui::NewFrame();
      restoreWindows();
      allWindows(frame);
      ImGui::Render();
      report(frame, "shown");
      ++frame;
    }
  }
  state();
  ImGui::GetIO().Fonts = NULL;
  ImGui::Shutdown();
  settings();
  uiAtlas.Clear();
  printf("%d frames\n", frame);
  return 0;
}
