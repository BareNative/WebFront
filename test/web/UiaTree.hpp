// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-06
//
// WebFront — tests/web
// Role: Reads, through UI Automation, the accessible tree that a window of this process exposes (WebView2 lifecycle case).
// Thread: any thread but the window's (it joins its own COM apartment) | Alloc: unrestricted
// LLM: test-only Windows probe; it measures what the engine exposes, it is not part of the library

#pragma once

#if defined(_WIN32)

    #include <webfront/system/WindowsCompat.hpp>

    #include <string>
    #include <vector>

    #include <UIAutomation.h>
    #include <windows.h>

namespace webfront::testing::uia {

/// The visible top-level window of this process, or nullptr.
inline HWND processWindow() {
    struct Search {
        DWORD process;
        HWND  found;
    } search{GetCurrentProcessId(), nullptr};
    EnumWindows(
        [](HWND window, LPARAM data) -> BOOL {
            auto& state  = *reinterpret_cast<Search*>(data);
            DWORD owner  = 0;
            GetWindowThreadProcessId(window, &owner);
            if (owner != state.process || !IsWindowVisible(window) || GetWindow(window, GW_OWNER))
                return TRUE;
            state.found = window;
            return FALSE;
        },
        reinterpret_cast<LPARAM>(&search));
    return search.found;
}

inline std::string narrow(const wchar_t* text) {
    if (!text || !*text)
        return {};
    const auto  length = WideCharToMultiByte(CP_UTF8, 0, text, -1, nullptr, 0, nullptr, nullptr);
    std::string result(static_cast<std::size_t>(length > 1 ? length - 1 : 0), '\0');
    if (length > 1)
        WideCharToMultiByte(CP_UTF8, 0, text, -1, result.data(), length, nullptr, nullptr);
    return result;
}

inline std::string controlType(CONTROLTYPEID type) {
    switch (type) {
        case UIA_ButtonControlTypeId:
            return "button";
        case UIA_CheckBoxControlTypeId:
            return "check box";
        case UIA_DocumentControlTypeId:
            return "document";
        case UIA_EditControlTypeId:
            return "edit";
        case UIA_GroupControlTypeId:
            return "group";
        case UIA_HyperlinkControlTypeId:
            return "link";
        case UIA_ImageControlTypeId:
            return "image";
        case UIA_PaneControlTypeId:
            return "pane";
        case UIA_TextControlTypeId:
            return "text";
        case UIA_WindowControlTypeId:
            return "window";
        case UIA_StatusBarControlTypeId:
            return "status bar";
        case UIA_TitleBarControlTypeId:
            return "title bar";
        case UIA_MenuBarControlTypeId:
            return "menu bar";
        case UIA_MenuItemControlTypeId:
            return "menu item";
        case UIA_CustomControlTypeId:
            return "custom";
        default:
            return "type " + std::to_string(type);
    }
}

/**
 * Every element under `window`, one line each: "<control type> <name>", then " [on]" or " [off]" for a toggle, " [polite]"
 * or " [assertive]" for a live region and " (heading N)" for a heading. Empty when UI Automation cannot be reached.
 */
inline std::vector<std::string> tree(HWND window) {
    std::vector<std::string> lines;
    const auto               initialized = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (FAILED(initialized))
        return lines;
    {
        IUIAutomation*            automation = nullptr;
        IUIAutomationElement*     root       = nullptr;
        IUIAutomationCondition*   all        = nullptr;
        IUIAutomationCacheRequest* cache     = nullptr;
        IUIAutomationElementArray* found     = nullptr;
        const auto                 release   = [](auto*& pointer) {
            if (pointer)
                pointer->Release();
            pointer = nullptr;
        };
        if (SUCCEEDED(CoCreateInstance(__uuidof(CUIAutomation), nullptr, CLSCTX_INPROC_SERVER, __uuidof(IUIAutomation), reinterpret_cast<void**>(&automation)))
            && SUCCEEDED(automation->ElementFromHandle(window, &root)) && SUCCEEDED(automation->CreateTrueCondition(&all))
            && SUCCEEDED(automation->CreateCacheRequest(&cache))) {
            for (const auto property : {UIA_NamePropertyId, UIA_ControlTypePropertyId, UIA_ToggleToggleStatePropertyId, UIA_LiveSettingPropertyId,
                                        UIA_HeadingLevelPropertyId})
                cache->AddProperty(property);
            cache->AddPattern(UIA_TogglePatternId);
            if (SUCCEEDED(root->FindAllBuildCache(TreeScope_Descendants, all, cache, &found)) && found) {
                int count = 0;
                found->get_Length(&count);
                for (int index = 0; index < count; ++index) {
                    IUIAutomationElement* element = nullptr;
                    if (FAILED(found->GetElement(index, &element)) || !element)
                        continue;
                    BSTR          name = nullptr;
                    CONTROLTYPEID type = 0;
                    element->get_CachedName(&name);
                    element->get_CachedControlType(&type);
                    auto line = controlType(type) + " " + narrow(name);
                    SysFreeString(name);
                    VARIANT value;
                    VariantInit(&value);
                    if (SUCCEEDED(element->GetCachedPropertyValueEx(UIA_ToggleToggleStatePropertyId, TRUE, &value)) && value.vt == VT_I4)
                        line += value.lVal == ToggleState_On ? " [on]" : value.lVal == ToggleState_Off ? " [off]" : " [mixed]";
                    VariantClear(&value);
                    if (SUCCEEDED(element->GetCachedPropertyValueEx(UIA_LiveSettingPropertyId, TRUE, &value)) && value.vt == VT_I4 && value.lVal != Off)
                        line += value.lVal == Polite ? " [polite]" : " [assertive]";
                    VariantClear(&value);
                    if (SUCCEEDED(element->GetCachedPropertyValueEx(UIA_HeadingLevelPropertyId, TRUE, &value)) && value.vt == VT_I4
                        && value.lVal >= HeadingLevel1 && value.lVal <= HeadingLevel9)
                        line += " (heading " + std::to_string(value.lVal - HeadingLevel1 + 1) + ")";
                    VariantClear(&value);
                    lines.push_back(std::move(line));
                    element->Release();
                }
            }
        }
        release(found);
        release(cache);
        release(all);
        release(root);
        release(automation);
    }
    CoUninitialize();
    return lines;
}

}  // namespace webfront::testing::uia

#endif
