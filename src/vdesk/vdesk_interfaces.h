#pragma once

// Undocumented shell interfaces for virtual desktops. Microsoft changes the interface IDs
// whenever a method table changes, so an ID that the shell still answers to is the evidence that
// the layout below still applies. Everything here is for the Windows 11 24H2 servicing line
// (builds 26100 and 26200), cross-checked against MScholtes/VirtualDesktop
// (VirtualDesktop11-24H2.cs) and Ciantic/VirtualDesktopAccessor (interfaces.rs).
//
// Only the leading methods that Reopener calls are declared. Later slots exist in the shell's
// table and are simply never reached.

#include <windows.h>

#include <objectarray.h>
#include <unknwn.h>

namespace reopener::vdesk_internal {

// {C2F03A33-21F5-47FA-B4BB-156362A2F239}
inline constexpr GUID kClsidImmersiveShell = {
    0xC2F03A33, 0x21F5, 0x47FA, {0xB4, 0xBB, 0x15, 0x63, 0x62, 0xA2, 0xF2, 0x39}};

// {C5E0CDCA-7B6E-41B2-9FC4-D93975CC467B}
inline constexpr GUID kClsidVirtualDesktopManagerInternal = {
    0xC5E0CDCA, 0x7B6E, 0x41B2, {0x9F, 0xC4, 0xD9, 0x39, 0x75, 0xCC, 0x46, 0x7B}};

// The shell's handle on one top-level window. Reopener never calls into it; it is only passed
// from the view collection to the desktop manager.
struct DECLSPEC_UUID("372E1D3B-38D3-42E4-A15B-8AB2B178F513") DECLSPEC_NOVTABLE IApplicationView
    : public IUnknown {};

struct DECLSPEC_UUID("1841C6D7-4F9D-42C0-AF41-8747538F10E5") DECLSPEC_NOVTABLE
    IApplicationViewCollection : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE GetViews(IObjectArray** views) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetViewsByZOrder(IObjectArray** views) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetViewsByAppUserModelId(PCWSTR id,
                                                               IObjectArray** views) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetViewForHwnd(HWND hwnd, IApplicationView** view) = 0;
};

struct DECLSPEC_UUID("3F07F4BE-B107-441A-AF0F-39D82529072C") DECLSPEC_NOVTABLE IVirtualDesktop
    : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE IsViewVisible(IApplicationView* view, BOOL* visible) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetId(GUID* id) = 0;
};

struct DECLSPEC_UUID("53F5CA0B-158F-4124-900C-057158060B27") DECLSPEC_NOVTABLE
    IVirtualDesktopManagerInternal : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE GetCount(UINT* count) = 0;
    virtual HRESULT STDMETHODCALLTYPE MoveViewToDesktop(IApplicationView* view,
                                                        IVirtualDesktop* desktop) = 0;
    virtual HRESULT STDMETHODCALLTYPE CanViewMoveDesktops(IApplicationView* view,
                                                          BOOL* canMove) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetCurrentDesktop(IVirtualDesktop** desktop) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetDesktops(IObjectArray** desktops) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetAdjacentDesktop(IVirtualDesktop* from, int direction,
                                                         IVirtualDesktop** desktop) = 0;
    virtual HRESULT STDMETHODCALLTYPE SwitchDesktop(IVirtualDesktop* desktop) = 0;
    virtual HRESULT STDMETHODCALLTYPE SwitchDesktopAndMoveForegroundView(
        IVirtualDesktop* desktop) = 0;
    virtual HRESULT STDMETHODCALLTYPE CreateDesktop(IVirtualDesktop** desktop) = 0;
    virtual HRESULT STDMETHODCALLTYPE MoveDesktop(IVirtualDesktop* desktop, int index) = 0;
    virtual HRESULT STDMETHODCALLTYPE RemoveDesktop(IVirtualDesktop* desktop,
                                                    IVirtualDesktop* fallback) = 0;
    virtual HRESULT STDMETHODCALLTYPE FindDesktop(const GUID* id, IVirtualDesktop** desktop) = 0;
};

}  // namespace reopener::vdesk_internal
