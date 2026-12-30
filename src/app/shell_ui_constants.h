#pragma once

#include <Windows.h>
#include "ui/vst_base_palette.h"

namespace solo::app::shell_ui {
namespace commands {
inline constexpr UINT kThemeDark = 1020;
inline constexpr UINT kThemeLight = 1021;
}
namespace layout {
inline constexpr LONG kChainRowHeight = 38;
inline constexpr LONG kChainTop = 36;
inline constexpr LONG kChainFooterHeight = 36;
inline constexpr LONG kHeaderHeight = 32;
inline constexpr LONG kHeaderMenuButtonWidth = 24;
inline constexpr LONG kHeaderMenuLeft = 4;
inline constexpr LONG kHeaderModeLeft = 56;
inline constexpr LONG kHeaderButtonHeight = 24;
inline constexpr LONG kHeaderButtonTop = 4;
inline constexpr LONG kHeaderTitleGap = 10;
inline constexpr LONG kHeaderModeWidth = 48;
inline constexpr LONG kHeaderModeHeight = 22;
inline constexpr LONG kHeaderModeTop = 5;
inline constexpr LONG kHeaderWindowButtonWidth = 22;
inline constexpr LONG kHeaderWindowButtonHeight = 20;
inline constexpr LONG kHeaderWindowButtonTop = 6;
inline constexpr LONG kHeaderWindowButtonGap = 1;
inline constexpr LONG kHeaderWindowRightPadding = 4;
inline constexpr int kHeaderCornerRadius = 11;
inline constexpr LONG kHeaderPowerButtonLeft = 30;
inline constexpr LONG kHeaderPowerButtonWidth = 22;
inline constexpr int kHeaderModeFontHeight = -9;
inline constexpr int kHeaderFontHeight = -10;
inline constexpr int kHeaderTitleFontHeight = -12;
inline constexpr LONG kOpenButtonHorizontalInset = 8;
inline constexpr LONG kSoloOpenButtonTop = 42;
inline constexpr LONG kSoloOpenButtonBottom = 70;
inline constexpr int kOpenButtonCornerRadius = 10;
inline constexpr LONG kAddButtonTopInset = 32;
inline constexpr LONG kAddButtonBottomInset = 4;
inline constexpr LONG kChainCardHorizontalInset = 8;
inline constexpr LONG kChainCardVerticalInset = 2;
inline constexpr int kChainCardCornerRadius = 8;
inline constexpr LONG kChainHandleLeftInset = 5;
inline constexpr LONG kChainHandleWidth = 18;
inline constexpr LONG kChainNameLeftInset = 28;
inline constexpr LONG kChainNameRightInset = 98;
inline constexpr LONG kChainModeWidth = 44;
inline constexpr LONG kChainModeRightInset = 34;
inline constexpr LONG kChainModeVerticalInset = 8;
inline constexpr int kChainModeCornerRadius = 6;
inline constexpr LONG kChainRemoveRightInset = 7;
inline constexpr LONG kChainRemoveWidth = 16;
inline constexpr LONG kChainRemoveHeight = 16;
inline constexpr int kChainRemoveCornerRadius = 10;
inline constexpr int kChainRemoveStrokeWidth = 2;
inline constexpr LONG kChainRemoveGlyphInset = 3;
inline constexpr LONG kChainScrollbarLeftInset = 5;
inline constexpr LONG kChainScrollbarRightInset = 1;
inline constexpr int kChainScrollbarMinimumThumbHeight = 16;
inline constexpr int kChainStateFontHeight = kHeaderFontHeight;
inline constexpr int kChainNameFontHeight = -11;
}  // namespace layout

namespace plugin_editor {
inline constexpr int kHeaderHeight = 32;
inline constexpr int kBorderWidth = 1;
inline constexpr int kCloseInset = 5;
inline constexpr int kCloseSize = 22;
inline constexpr int kGainMinimumLeft = 12;
inline constexpr int kGainRegionWidth = 122;
inline constexpr int kGainTop = 5;
inline constexpr int kGainBottom = 27;
inline constexpr int kGainCloseGap = 8;
inline constexpr int kGainTrackLeftInset = 4;
inline constexpr int kGainTrackRightInset = 44;
inline constexpr int kCloseHoverRadius = 7;
inline constexpr int kCloseGlyphArm = 4;
inline constexpr int kTitleLeftInset = 11;
inline constexpr int kTitleGainGap = 6;
inline constexpr int kGainTrackThickness = 2;
inline constexpr int kGainZeroTickTop = 3;
inline constexpr int kGainZeroTickBottom = 4;
inline constexpr int kGainThumbRadius = 3;
inline constexpr int kGainValueLabelGap = 5;
inline constexpr int kResizeEdge = 5;
}  // namespace plugin_editor

namespace theme {
// Approximate the flat navy and cyan colors used by MediaPlayer VST.
inline COLORREF kPanelRaised = RGB(18, 33, 48);
inline COLORREF kControlBackground = RGB(12, 22, 35);
inline COLORREF kBorder = RGB(39, 73, 97);
inline COLORREF kAccent = RGB(6, 201, 255);
inline COLORREF kAccentDim = RGB(0, 178, 235);
inline COLORREF kModeOnFill = RGB(20, 56, 86);
inline COLORREF kModeOnBorder = kAccent;
inline COLORREF kModeBypassFill = RGB(37, 48, 58);
inline COLORREF kModeBypassBorder = RGB(110, 132, 145);
inline COLORREF kModeBypassText = RGB(180, 194, 202);
inline COLORREF kModeMixFill = RGB(17, 49, 40);
inline COLORREF kModeMixBorder = RGB(50, 205, 130);
inline COLORREF kText = RGB(231, 244, 251);
inline COLORREF kMuted = RGB(119, 148, 168);
inline COLORREF kShellBackground = kControlBackground;
inline COLORREF kHeaderBackground = RGB(12, 30, 51);
inline COLORREF kHeaderDivider = kBorder;
inline COLORREF kHeaderOutline = kBorder;
inline COLORREF kHeaderAccent = kAccent;
inline COLORREF kHeaderButton = kHeaderBackground;
inline COLORREF kHeaderButtonHover = kPanelRaised;
inline COLORREF kHeaderButtonPressed = kAccentDim;
inline COLORREF kHeaderButtonBorder = kBorder;
inline COLORREF kHeaderText = kText;
inline COLORREF kHeaderTextActive = kText;
inline COLORREF kHeaderTextMuted = kMuted;
inline COLORREF kHeaderCloseFill = kPanelRaised;
inline COLORREF kHeaderCloseAccent = kAccent;
inline COLORREF kHeaderWindowGlyph = kText;
inline bool kLightTheme = false;
inline void Apply(bool light) {
  kLightTheme = light;
  const auto& p = light ? vst_base::kLight : vst_base::kDark;
  const auto c=[](vst_base::Color v) -> COLORREF { return RGB(v.r,v.g,v.b); };
  kPanelRaised=c(p.surface);kControlBackground=c(p.background);kBorder=c(p.border);
  kAccent=c(p.accent);kAccentDim=c(p.action);
  kModeOnFill=c(p.selection);kModeOnBorder=kAccent;
  kModeBypassFill=c(p.bypassFill);kModeBypassBorder=c(p.bypassBorder);kModeBypassText=c(p.bypassText);
  kModeMixFill=c(p.successFill);kModeMixBorder=c(p.success);
  kText=c(p.text);kMuted=c(p.mutedText);kShellBackground=kControlBackground;
  kHeaderBackground=c(p.header);kHeaderDivider=kBorder;kHeaderOutline=kBorder;
  kHeaderAccent=kAccent;kHeaderButton=kHeaderBackground;kHeaderButtonHover=kPanelRaised;
  kHeaderButtonPressed=kAccentDim;kHeaderButtonBorder=kBorder;
  kHeaderText=kText;kHeaderTextActive=kText;kHeaderTextMuted=kMuted;
  kHeaderCloseFill=kPanelRaised;kHeaderCloseAccent=kAccent;kHeaderWindowGlyph=kText;
}}  // namespace theme
}  // namespace solo::app::shell_ui
