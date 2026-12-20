#pragma once

// ShoC style PDA contacts window (pda_contacts_new.xml):
// stalkers in PDA range on the left, selected stalker's biography on the right

#include "xrUICore/Windows/UIWindow.h"
#include "xrUICore/XML/xrUIXmlParser.h"

class CUIScrollView;
class CUIPdaContactItem;

class CUIPdaContactsWnd final : public CUIWindow
{
    using inherited = CUIWindow;

    CUIScrollView* m_list{};
    CUIScrollView* m_details{};
    CUIXml m_char_xml;

    xr_vector<u16> m_contacts;
    u16 m_selected{ u16(-1) };
    u32 m_last_update{};

public:
    CUIPdaContactsWnd() : CUIWindow("CUIPdaContactsWnd") {}

    bool Init();
    void Reload();

    void Show(bool status) override;
    void Update() override;

    void SelectContact(CUIPdaContactItem* item);

    pcstr GetDebugType() override { return "CUIPdaContactsWnd"; }

private:
    void GetContacts(xr_vector<u16>& ids) const;
};
