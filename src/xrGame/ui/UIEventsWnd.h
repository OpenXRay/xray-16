#pragma once

// ShoC style PDA tasks window (pda_events.xml + job_item.xml):
// task list with objectives on the left, description or map on the right

#include "xrUICore/Windows/UIWindow.h"
#include "xrUICore/XML/xrUIXmlParser.h"
#include "GameTaskDefs.h"

class CUIMapWnd;
class CUIStatic;
class CUI3tButton;
class CUICheckButton;
class CUITabControl;
class CUIScrollView;
class CGameTask;
class UIHint;

class CUIEventsWnd final : public CUIWindow
{
    using inherited = CUIWindow;

    enum EFilter
    {
        eFilterActive = 0,
        eFilterAccomplished,
        eFilterFailed,
    };

    CUITabControl* m_filter{};
    CUICheckButton* m_primary_or_all{};
    CUIScrollView* m_list{};

    CUIWindow* m_descr_wnd{};
    CUIScrollView* m_descr_view{};
    CUIMapWnd* m_map_wnd{};

    CUIXml m_ui_xml;
    CUIXml m_item_xml;
    UIHint* m_hint_wnd;
    u32 m_actual_frame{};
    bool m_primary_only{};

public:
    CUIEventsWnd(UIHint* hint);
    ~CUIEventsWnd() override;

    bool Init();
    void Reload();

    void Show(bool status) override;
    void Update() override;
    void Draw() override;
    void SendMessage(CUIWindow* pWnd, s16 msg, void* pData) override;
    void Reset() override;

    void ShowDescription(CGameTask* task, TASK_OBJECTIVE_ID idx);
    void ShowOnMap(CGameTask* task, TASK_OBJECTIVE_ID idx);
    void SetActiveObjective(CGameTask* task, TASK_OBJECTIVE_ID idx);

    CUIXml& ItemXml() { return m_item_xml; }

    pcstr GetDebugType() override { return "CUIEventsWnd"; }

private:
    bool TaskPassesFilter(CGameTask* task) const;
    void ShowMap(bool show) const;
};

class CUITaskRootItem final : public CUIWindow
{
    using inherited = CUIWindow;

    CUIEventsWnd* m_owner;
    CGameTask* m_task;

    CUIStatic* m_image{};
    CUIStatic* m_caption{};
    CUIStatic* m_caption_time{};
    CUIStatic* m_rem_time{};
    CUI3tButton* m_descr_btn{};
    CUI3tButton* m_location_btn{};

public:
    CUITaskRootItem(CUIEventsWnd* owner, CGameTask* task);

    void Init();
    void Update() override;
    void SendMessage(CUIWindow* pWnd, s16 msg, void* pData) override;

    pcstr GetDebugType() override { return "CUITaskRootItem"; }
};

class CUITaskSubItem final : public CUIWindow
{
    using inherited = CUIWindow;

    CUIEventsWnd* m_owner;
    CGameTask* m_task;
    TASK_OBJECTIVE_ID m_idx;
    ETaskState m_state{ eTaskStateDummy };

    CUIStatic* m_state_image{};
    CUIStatic* m_description{};
    CUIStatic* m_active_image{};
    CUI3tButton* m_pointer_btn{};
    CUI3tButton* m_descr_btn{};

    u32 m_color_active{};
    u32 m_color_accomplished{};
    u32 m_color_failed{};

public:
    CUITaskSubItem(CUIEventsWnd* owner, CGameTask* task, TASK_OBJECTIVE_ID idx);

    void Init();
    void Update() override;
    void SendMessage(CUIWindow* pWnd, s16 msg, void* pData) override;

    pcstr GetDebugType() override { return "CUITaskSubItem"; }
};
