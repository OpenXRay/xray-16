#include "StdAfx.h"
#include "UIEventsWnd.h"
#include "UIMapWnd.h"
#include "UIXmlInit.h"
#include "UIHelper.h"
#include "UIInventoryUtilities.h"
#include "xrUICore/Static/UIStatic.h"
#include "xrUICore/Buttons/UI3tButton.h"
#include "xrUICore/Buttons/UICheckButton.h"
#include "xrUICore/TabControl/UITabControl.h"
#include "xrUICore/ScrollView/UIScrollView.h"
#include "xrUICore/Windows/UIFrameWindow.h"
#include "xrUICore/Windows/UIFrameLineWnd.h"
#include "xrUICore/Static/UIAnimatedStatic.h"
#include "GameTask.h"
#include "GametaskManager.h"
#include "map_location.h"
#include "Level.h"

constexpr pcstr PDA_EVENTS_XML = "pda_events.xml";
constexpr pcstr JOB_ITEM_XML = "job_item.xml";

namespace
{
// Window's height so that it fits all its visible children
float ChildrenBottom(CUIWindow* wnd)
{
    float bottom = 0.0f;
    for (CUIWindow* child : wnd->GetChildWndList())
    {
        if (child->IsShown())
            bottom = std::max(bottom, child->GetWndPos().y + child->GetHeight());
    }
    return bottom;
}

u32 ReadColor(const CUIXml& xml, pcstr path)
{
    return color_argb(xml.ReadAttribInt(path, 0, "a", 255), xml.ReadAttribInt(path, 0, "r", 255),
        xml.ReadAttribInt(path, 0, "g", 255), xml.ReadAttribInt(path, 0, "b", 255));
}

void SetIcon(CUIStatic* image, const SGameTaskObjective& objective)
{
    if (objective.m_icon_texture_name.size() && image->InitTexture(objective.m_icon_texture_name.c_str(), false))
    {
        // m_icon_rect stores x, y, width, height
        const Frect& r = objective.m_icon_rect;
        Frect rect;
        rect.set(r.x1, r.y1, r.x1 + r.x2, r.y1 + r.y2);
        image->SetTextureRect(rect);
        image->SetStretchTexture(true);
        image->TextureOn();
    }
    else
        image->TextureOff();
}
} // namespace

CUIEventsWnd::CUIEventsWnd(UIHint* hint) : CUIWindow("CUIEventsWnd"), m_hint_wnd(hint) {}

CUIEventsWnd::~CUIEventsWnd() { xr_delete(m_map_wnd); }

bool CUIEventsWnd::Init()
{
    if (!m_ui_xml.Load(CONFIG_PATH, UI_PATH, UI_PATH_DEFAULT, PDA_EVENTS_XML, false))
        return false;
    if (!m_item_xml.Load(CONFIG_PATH, UI_PATH, UI_PATH_DEFAULT, JOB_ITEM_XML, false))
        return false;

    CUIXml& xml = m_ui_xml;
    CUIXmlInit::InitWindow(xml, "main_wnd", 0, this);

    // Left side: task list
    CUIFrameWindow* left = UIHelper::CreateFrameWindow(xml, "main_wnd:left_frame", this);
    CUIXmlInit::InitAutoStaticGroup(xml, "main_wnd:left_frame", 0, left);

    CUIFrameLineWnd* header = UIHelper::CreateFrameLine(xml, "main_wnd:left_frame:left_frame_header", left, false);
    if (header)
    {
        std::ignore = UIHelper::CreateStatic(xml, "main_wnd:left_frame:left_frame_header:title", header, false);
        if (xml.NavigateToNode("main_wnd:left_frame:left_frame_header:anim_static"))
        {
            auto* anim = xr_new<CUIAnimatedStatic>();
            anim->SetAutoDelete(true);
            header->AttachChild(anim);
            CUIXmlInit::InitAnimatedStatic(xml, "main_wnd:left_frame:left_frame_header:anim_static", 0, anim);
        }
    }

    m_list = UIHelper::CreateScrollView(xml, "main_wnd:left_frame:list", left);

    m_primary_or_all = UIHelper::CreateCheck(xml, "main_wnd:left_frame:primary_or_all", left, false);

    m_filter = xr_new<CUITabControl>();
    m_filter->SetAutoDelete(true);
    left->AttachChild(m_filter);
    CUIXmlInit::InitTabControl(xml, "main_wnd:left_frame:filter_tab", 0, m_filter, true, true);
    m_filter->SetActiveTabByIndex(eFilterActive);

    // Right side: description or map
    auto* right = xr_new<CUIWindow>("Right frame");
    right->SetAutoDelete(true);
    AttachChild(right);
    CUIXmlInit::InitWindow(xml, "main_wnd:right_frame", 0, right);

    m_descr_wnd = UIHelper::CreateFrameWindow(xml, "main_wnd:right_frame:task_descr_view:main_frame", right);
    CUIXmlInit::InitAutoStaticGroup(xml, "main_wnd:right_frame:task_descr_view:main_frame", 0, m_descr_wnd);
    if (auto* descr_header = UIHelper::CreateFrameLine(
        xml, "main_wnd:right_frame:task_descr_view:main_frame:header_frame_line", m_descr_wnd, false))
    {
        std::ignore = UIHelper::CreateStatic(
            xml, "main_wnd:right_frame:task_descr_view:main_frame:header_frame_line:title", descr_header, false);
    }
    m_descr_view =
        UIHelper::CreateScrollView(xml, "main_wnd:right_frame:task_descr_view:main_frame:scroll_view", m_descr_wnd);

    m_map_wnd = xr_new<CUIMapWnd>(m_hint_wnd);
    m_map_wnd->SetAutoDelete(false);
    if (!m_map_wnd->Init(PDA_EVENTS_XML, "main_wnd:right_frame:map_wnd", false))
    {
        xr_delete(m_map_wnd);
        return false;
    }
    right->AttachChild(m_map_wnd);

    // Map is shown on first PDA open: level maps aren't ready yet at this point
    m_descr_wnd->Show(false);
    return true;
}

void CUIEventsWnd::ShowMap(bool show) const
{
    m_map_wnd->Show(show);
    m_descr_wnd->Show(!show);
}

void CUIEventsWnd::Show(bool status)
{
    inherited::Show(status);
    if (m_map_wnd)
    {
        m_map_wnd->Show(status && !m_descr_wnd->IsShown());
        m_map_wnd->HideCurHint();
    }
    if (status)
        Reload();
}

void CUIEventsWnd::Reset()
{
    inherited::Reset();
    if (m_map_wnd)
        m_map_wnd->ResetAll();
}

void CUIEventsWnd::Update()
{
    const bool primaryOnly = m_primary_or_all && m_primary_or_all->GetCheck();
    if (Level().GameTaskManager().ActualFrame() != m_actual_frame || primaryOnly != m_primary_only)
        Reload();
    inherited::Update();
}

void CUIEventsWnd::Draw()
{
    inherited::Draw();
    if (m_map_wnd && m_map_wnd->IsShown())
        m_map_wnd->DrawHint();
}

void CUIEventsWnd::SendMessage(CUIWindow* pWnd, s16 msg, void* pData)
{
    if (pWnd == m_filter && msg == TAB_CHANGED)
    {
        Reload();
        return;
    }
    inherited::SendMessage(pWnd, msg, pData);
}

bool CUIEventsWnd::TaskPassesFilter(CGameTask* task) const
{
    if (m_primary_only && task->GetTaskType() != eTaskTypeStoryline)
        return false;

    switch (m_filter->GetActiveIndex())
    {
    case eFilterActive: return task->GetTaskState() == eTaskStateInProgress;
    case eFilterAccomplished: return task->GetTaskState() == eTaskStateCompleted;
    case eFilterFailed: return task->GetTaskState() == eTaskStateFail;
    default: return true;
    }
}

void CUIEventsWnd::Reload()
{
    m_actual_frame = Level().GameTaskManager().ActualFrame();
    m_primary_only = m_primary_or_all && m_primary_or_all->GetCheck();

    m_list->Clear();

    const vGameTasks& tasks = Level().GameTaskManager().GetGameTasks();
    // Newest tasks first, like in original
    for (auto it = tasks.rbegin(); it != tasks.rend(); ++it)
    {
        CGameTask* task = it->game_task;
        if (!task || !TaskPassesFilter(task))
            continue;

        auto* root = xr_new<CUITaskRootItem>(this, task);
        root->Init();
        m_list->AddWindow(root, true);

        for (TASK_OBJECTIVE_ID idx = 1; idx < task->GetObjectivesCount(); ++idx)
        {
            auto* sub = xr_new<CUITaskSubItem>(this, task, idx);
            sub->Init();
            m_list->AddWindow(sub, true);
        }
    }
}

void CUIEventsWnd::ShowDescription(CGameTask* task, TASK_OBJECTIVE_ID idx)
{
    ShowMap(false);
    m_descr_view->Clear();

    constexpr pcstr text_path = "main_wnd:right_frame:task_descr_view:main_frame:scroll_view:objective_item:text_cont";

    const auto addText = [&](pcstr text)
    {
        if (!text || !text[0])
            return;
        auto* item = xr_new<CUIStatic>("Objective description");
        CUIXmlInit::InitStatic(m_ui_xml, text_path, 0, item);
        item->SetWndPos({ item->GetWndPos().x, 0.0f });
        item->SetTextComplexMode(true);
        item->SetTextST(text);
        item->AdjustHeightToText();
        m_descr_view->AddWindow(item, true);
    };

    // Root: task title and description, then each objective description
    const SGameTaskObjective& root = task->Objective(ROOT_TASK_OBJECTIVE);
    addText(root.m_Title.c_str());
    if (root.m_Description != root.m_Title)
        addText(root.m_Description.c_str());

    for (TASK_OBJECTIVE_ID i = 1; i < task->GetObjectivesCount(); ++i)
    {
        if (idx != ROOT_TASK_OBJECTIVE && i != idx)
            continue;
        addText(task->Objective(i).m_Description.c_str());
    }
    m_descr_view->ScrollToBegin();
}

void CUIEventsWnd::ShowOnMap(CGameTask* task, TASK_OBJECTIVE_ID idx)
{
    ShowMap(true);

    CMapLocation* ml = task->Objective(idx).LinkedMapLocation();
    if (!ml)
        ml = task->LinkedMapLocation();
    if (!ml)
        return;

    ml->EnableSpot();
    ml->CalcPosition();
    m_map_wnd->SetTargetMap(ml->GetLevelName(), ml->GetPosition(), true);
}

void CUIEventsWnd::SetActiveObjective(CGameTask* task, TASK_OBJECTIVE_ID idx)
{
    Level().GameTaskManager().SetActiveTask(task, idx);
}

//-----------------------------------------------------------------------------

CUITaskRootItem::CUITaskRootItem(CUIEventsWnd* owner, CGameTask* task)
    : CUIWindow("CUITaskRootItem"), m_owner(owner), m_task(task) {}

void CUITaskRootItem::Init()
{
    CUIXml& xml = m_owner->ItemXml();
    CUIXmlInit::InitWindow(xml, "task_root_item", 0, this);

    m_image = UIHelper::CreateStatic(xml, "task_root_item:image", this, false);
    m_caption = UIHelper::CreateStatic(xml, "task_root_item:caption", this);
    m_caption_time = UIHelper::CreateStatic(xml, "task_root_item:caption_time", this, false);
    m_rem_time = UIHelper::CreateStatic(xml, "task_root_item:rem_time", this, false);
    m_descr_btn = UIHelper::Create3tButton(xml, "task_root_item:switch_description_btn", this, false);
    m_location_btn = UIHelper::Create3tButton(xml, "task_root_item:location_btn", this, false);

    const SGameTaskObjective& root = m_task->Objective(ROOT_TASK_OBJECTIVE);

    if (m_image)
        SetIcon(m_image, root);

    m_caption->SetTextST(root.m_Title.c_str());
    m_caption->AdjustHeightToText();

    if (m_caption_time)
    {
        // Numeric date like PDA clock: ShoC has no month names in string table
        const auto time = InventoryUtilities::GetTimeAsString(root.m_ReceiveTime, InventoryUtilities::etpTimeToMinutes);
        const auto date = InventoryUtilities::GetDateAsString(root.m_ReceiveTime, InventoryUtilities::edpDateToDay, '/', true);
        string128 buf;
        xr_sprintf(buf, "%s %s", time.c_str(), date.c_str());
        m_caption_time->SetText(buf);
    }

    if (m_location_btn)
        m_location_btn->Show(m_task->LinkedMapLocation() != nullptr);

    Update();
    SetHeight(ChildrenBottom(this));
}

void CUITaskRootItem::Update()
{
    inherited::Update();
    if (!m_rem_time)
        return;

    const SGameTaskObjective& root = m_task->Objective(ROOT_TASK_OBJECTIVE);
    const bool timed = root.m_ReceiveTime != root.m_TimeToComplete && m_task->GetTaskState() == eTaskStateInProgress;
    m_rem_time->Show(timed);
    if (timed)
    {
        string256 buf;
        InventoryUtilities::GetTimePeriodAsString(buf, sizeof(buf), Level().GetGameTime(), root.m_TimeToComplete);
        m_rem_time->SetText(buf);
    }
}

void CUITaskRootItem::SendMessage(CUIWindow* pWnd, s16 msg, void* pData)
{
    if (msg == BUTTON_CLICKED)
    {
        if (pWnd == m_descr_btn)
            m_owner->ShowDescription(m_task, ROOT_TASK_OBJECTIVE);
        else if (pWnd == m_location_btn)
            m_owner->ShowOnMap(m_task, m_task->ActiveObjectiveIdx());
        return;
    }
    inherited::SendMessage(pWnd, msg, pData);
}

//-----------------------------------------------------------------------------

CUITaskSubItem::CUITaskSubItem(CUIEventsWnd* owner, CGameTask* task, TASK_OBJECTIVE_ID idx)
    : CUIWindow("CUITaskSubItem"), m_owner(owner), m_task(task), m_idx(idx) {}

void CUITaskSubItem::Init()
{
    CUIXml& xml = m_owner->ItemXml();
    CUIXmlInit::InitWindow(xml, "task_sub_item", 0, this);

    m_state_image = UIHelper::CreateStatic(xml, "task_sub_item:state_image", this, false);
    m_description = UIHelper::CreateStatic(xml, "task_sub_item:description", this);
    m_active_image = UIHelper::CreateStatic(xml, "task_sub_item:active_objecttive_image", this, false);
    m_pointer_btn = UIHelper::Create3tButton(xml, "task_sub_item:show_pointer_btn", this, false);
    m_descr_btn = UIHelper::Create3tButton(xml, "task_sub_item:show_descr_btn", this, false);

    m_color_active = ReadColor(xml, "task_sub_item:description:text_colors:active");
    m_color_accomplished = ReadColor(xml, "task_sub_item:description:text_colors:accomplished");
    m_color_failed = ReadColor(xml, "task_sub_item:description:text_colors:failed");

    m_description->SetTextST(m_task->Objective(m_idx).m_Description.c_str());
    m_description->AdjustHeightToText();

    Update();
    SetHeight(std::max(GetHeight(), ChildrenBottom(this)));
}

void CUITaskSubItem::Update()
{
    inherited::Update();

    const ETaskState state = m_task->ObjectiveState(m_idx);
    if (m_state_image && state != m_state)
    {
        switch (state)
        {
        case eTaskStateCompleted: m_state_image->InitTexture("ui_icons_PDA_subtask_accomplished"); break;
        case eTaskStateFail: m_state_image->InitTexture("ui_icons_PDA_subtask_failed"); break;
        default: m_state_image->InitTexture("ui_icons_PDA_subtask_active"); break;
        }
    }

    switch (state)
    {
    case eTaskStateCompleted: m_description->SetTextColor(m_color_accomplished); break;
    case eTaskStateFail: m_description->SetTextColor(m_color_failed); break;
    default: m_description->SetTextColor(m_color_active); break;
    }

    m_state = state;

    const bool isActive = state == eTaskStateInProgress && m_task->ActiveObjectiveIdx() == m_idx &&
        Level().GameTaskManager().ActiveTask(m_task->GetTaskType()) == m_task;
    if (m_active_image)
        m_active_image->Show(isActive);
    if (m_pointer_btn)
        m_pointer_btn->Show(!isActive && state == eTaskStateInProgress);
}

void CUITaskSubItem::SendMessage(CUIWindow* pWnd, s16 msg, void* pData)
{
    if (msg == BUTTON_CLICKED)
    {
        if (pWnd == m_pointer_btn)
        {
            m_owner->SetActiveObjective(m_task, m_idx);
            m_owner->ShowOnMap(m_task, m_idx);
        }
        else if (pWnd == m_descr_btn)
            m_owner->ShowDescription(m_task, m_idx);
        return;
    }
    inherited::SendMessage(pWnd, msg, pData);
}
