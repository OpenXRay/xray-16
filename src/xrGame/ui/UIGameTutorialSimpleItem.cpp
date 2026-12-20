#include "pch_script.h"
#include "UIGameTutorial.h"
#include "xrUICore/Static/UIStatic.h"
#include "xrUICore/Cursor/UICursor.h"
#include "UIXmlInit.h"
#include "Common/object_broker.h"
#include "xrEngine/xr_input.h"
#include "xrEngine/xr_level_controller.h"
#include "UIGameSP.h"
#include "Level.h"
#include "UIPdaWnd.h"
#include "UIActorMenu.h"
#include "UITalkWnd.h"
#include "MainMenu.h"
#include "xrScriptEngine/script_engine.hpp"
#include "ai_space.h"

extern ENGINE_API bool bShowPauseString;

CUISequenceSimpleItem::~CUISequenceSimpleItem()
{
    auto _I = m_subitems.begin();
    auto _E = m_subitems.end();
    for (; _I != _E; ++_I)
        _I->Stop();
    m_subitems.clear();
    m_sound.stop();
    delete_data(m_UIWindow);
}

bool CUISequenceSimpleItem::IsPlaying()
{
    if (m_time_start < 0.0f)
        return true;

    return (m_time_start + m_time_length) > (Device.dwTimeContinual / 1000.0f);
}

CUIWindow* find_child_window(CUIWindow* parent, const shared_str& _name)
{
    CUIWindow::WINDOW_LIST& wl = parent->GetChildWndList();
    auto _I = wl.begin();
    auto _E = wl.end();
    for (; _I != _E; ++_I)
        if ((*_I)->WindowName() == _name)
            return (*_I);

    return nullptr;
}

void CUISequenceSimpleItem::Load(CUIXml* xml, int idx)
{
    CUISequenceItem::Load(xml, idx);

    XML_NODE _stored_root = xml->GetLocalRoot();
    xml->SetLocalRoot(xml->NavigateToNode("item", idx));

    LPCSTR m_snd_name = xml->Read("sound", 0, "");
    if (m_snd_name && m_snd_name[0])
    {
        m_sound.create(m_snd_name, st_Effect, sg_Undefined);
        VERIFY(m_sound._handle() || !Engine.Sound.IsSoundEnabled());
    }
    m_time_length = xml->ReadFlt("length_sec", 0, 0);
    m_desired_cursor_pos.x = xml->ReadAttribFlt("cursor_pos", 0, "x", 0);
    m_desired_cursor_pos.y = xml->ReadAttribFlt("cursor_pos", 0, "y", 0);
    xr_strcpy(m_pda_section, xml->Read("pda_section", 0, ""));

    LPCSTR str = xml->Read("pause_state", 0, "ignore");
    m_flags.set(etiNeedPauseOn, 0 == xr_stricmp(str, "on"));
    m_flags.set(etiNeedPauseOff, 0 == xr_stricmp(str, "off"));
    m_flags.set(etiNeedPauseSound, 0 == xr_stricmp(str, "on"));

    str = xml->Read("guard_key", 0, NULL);
    m_continue_action_guard = kNOTBINDED;
    if (str && !xr_stricmp(str, "any"))
    {
        m_continue_action_guard = kLASTACTION;
        str = nullptr;
    }
    if (str)
    {
        m_continue_action_guard = ActionNameToId(str);
    }

    m_flags.set(etiCanBeStopped, (m_continue_action_guard == kNOTBINDED));

    LPCSTR str_grab_input = xml->Read("grab_input", 0, "on");
    m_flags.set(etiGrabInput, (0 == xr_stricmp(str_grab_input, "on") || 0 == xr_stricmp(str_grab_input, "1")));

    int actions_count = xml->GetNodesNum(0, 0, "action");
    m_actions.resize(actions_count);
    for (int idx = 0; idx < actions_count; ++idx)
    {
        SActionItem& itm = m_actions[idx];
        LPCSTR str = xml->ReadAttrib("action", idx, "id");
        itm.m_action = ActionNameToId(str);
        itm.m_bfinalize = !!xml->ReadAttribInt("action", idx, "finalize", FALSE);
        itm.m_functor = xml->Read(xml->GetLocalRoot(), "action", idx, "");
    }

    // ui-components
    m_UIWindow = xr_new<CUIWindow>("Window");
    m_UIWindow->SetAutoDelete(false);
    XML_NODE _lsr = xml->GetLocalRoot();

    CUIXmlInit::InitWindow(*xml, "main_wnd", 0, m_UIWindow);
    xml->SetLocalRoot(_lsr);

    // initialize auto_static
    int cnt = xml->GetNodesNum("main_wnd", 0, "auto_static");
    m_subitems.reserve(cnt);
    string64 sname;
    for (int i = 0; i < cnt; ++i)
    {
        XML_NODE _sr = xml->GetLocalRoot();
        xml->SetLocalRoot(xml->NavigateToNode("main_wnd", 0));

        xr_sprintf(sname, "auto_static_%d", i);
        const auto wnd = smart_cast<CUIStatic*>(find_child_window(m_UIWindow, sname));
        if (!wnd)
        {
#ifndef MASTER_GOLD
            VERIFY3(false, "Cannot find tutorial subitem", sname);
            Msg("! [%s] cannot find tutorial subitem: %s", __FUNCTION__, sname);
#endif
            continue;
        }

        SSubItem* _si = &m_subitems.emplace_back(wnd);
        _si->m_start = xml->ReadAttribFlt("auto_static", i, "start_time", 0);
        _si->m_length = xml->ReadAttribFlt("auto_static", i, "length_sec", 0);

        _si->m_wnd->TextItemControl()->SetTextComplexMode(true);
        _si->m_wnd->Show(false);
        if (!ShadowOfChernobylMode)
        {
            if (!ClearSkyMode)
                _si->m_wnd->SetWidth(_si->m_wnd->GetWidth() * UI().get_current_kx());
            else if (UI().is_widescreen())
                _si->m_wnd->SetWidth(_si->m_wnd->GetWidth() / 1.2f); // XXX: move 1.2f to UICore as a constant
        }

        if (UI().is_widescreen())
        {
            XML_NODE autostatic_node = xml->NavigateToNode("auto_static", i);
            XML_NODE ws_rect = xml->NavigateToNode(autostatic_node, "widescreen_rect", 0);
            if (ws_rect)
            {
                xml->SetLocalRoot(autostatic_node);

                Fvector2 pos, size;
                pos.x = xml->ReadAttribFlt("widescreen_rect", 0, "x");
                pos.y = xml->ReadAttribFlt("widescreen_rect", 0, "y");
                size.x = xml->ReadAttribFlt("widescreen_rect", 0, "width");
                size.y = xml->ReadAttribFlt("widescreen_rect", 0, "height");
                _si->m_wnd->SetWndPos(pos);
                _si->m_wnd->SetWndSize(size);
            }
        }

        xml->SetLocalRoot(_sr);
    }
    xml->SetLocalRoot(_stored_root);
}

void CUISequenceSimpleItem::SSubItem::Start()
{
    m_wnd->Show(true);
    m_wnd->ResetColorAnimation();
    m_visible = true;
}

void CUISequenceSimpleItem::SSubItem::Stop()
{
    m_wnd->Show(false);
    m_visible = false;
}

void CUISequenceSimpleItem::OnRender()
{
    if (m_time_start < -2.0f)
        m_time_start = -1.0f;
    else if (m_time_start < 0.0f)
        m_time_start = float(Device.dwTimeContinual) / 1000.0f;
}

float CUISequenceSimpleItem::current_factor()
{
    if (m_time_start < 0.0f || fis_zero(m_time_length))
        return 0.0f;
    else
        return ((Device.dwTimeContinual / 1000.0f) - m_time_start) / m_time_length;
}

void CUISequenceSimpleItem::Update()
{
    inherited::Update();
    float _start = (m_time_start < 0.0f) ? (float(Device.dwTimeContinual) / 1000.0f) : m_time_start;

    float gt = float(Device.dwTimeContinual) / 1000.0f;
    auto _I = m_subitems.begin();
    auto _E = m_subitems.end();
    for (; _I != _E; ++_I)
    {
        SSubItem& s = *_I;
        bool bPlaying = (gt > (_start + s.m_start - EPS)) && (gt < (_start + s.m_start + s.m_length + EPS));

        if (true == bPlaying && (false == s.m_visible))
            s.Start();
        else if ((false == bPlaying) && (true == s.m_visible))
            s.Stop();
    }

    if (g_pGameLevel && 0 == xr_strlen(m_pda_section))
    {
        CUIGameSP* ui_game_sp = smart_cast<CUIGameSP*>(CurrentGameUI());

        if (ui_game_sp)
        {
            if (ui_game_sp->GetPdaMenu().IsShown() || ui_game_sp->GetActorMenu().IsShown() ||
                ui_game_sp->TalkMenu->IsShown() || ui_game_sp->UIChangeLevelWnd->IsShown() ||
                (MainMenu()->IsActive() && !m_owner->m_flags.test(CUISequencer::etsOverMainMenu)))
                m_UIWindow->Show(false);
            else
                m_UIWindow->Show(true);
        }
    }
    if (m_desired_cursor_pos.x && m_desired_cursor_pos.y)
        GetUICursor().SetUICursorPosition(m_desired_cursor_pos);
}

void CUISequenceSimpleItem::Start()
{
    m_time_start = -3.0f;
    inherited::Start();
    m_flags.set(etiStoredPauseState, Device.Paused());

    if (m_flags.test(etiNeedPauseOn) && !m_flags.test(etiStoredPauseState))
    {
        Device.Pause(TRUE, TRUE, FALSE, "simpleitem_start");
        bShowPauseString = FALSE;
    }

    if (m_flags.test(etiNeedPauseOff) && m_flags.test(etiStoredPauseState))
        Device.Pause(FALSE, TRUE, FALSE, "simpleitem_start");

    if (m_flags.test(etiNeedPauseSound))
        Device.Pause(TRUE, FALSE, TRUE, "simpleitem_start");

    if (m_desired_cursor_pos.x && m_desired_cursor_pos.y)
        GetUICursor().SetUICursorPosition(m_desired_cursor_pos);

    m_owner->MainWnd()->AttachChild(m_UIWindow);

    if (m_sound._handle())
        m_sound.play(NULL, sm_2D);

    if (g_pGameLevel)
    {
        bool bShowPda = false;
        CUIGameSP* ui_game_sp = smart_cast<CUIGameSP*>(CurrentGameUI());

        if (!ui_game_sp)
        {
            Msg("! %s:: failed to get ui_game_sp", __FUNCTION__);
            return;
        }

        CUIPdaWnd& pda = ui_game_sp->GetPdaMenu();
        if (!xr_stricmp(m_pda_section, "pda_map"))
        {
            pda.Show_MapWnd(true);
            bShowPda = true;
        }
        else if (!xr_stricmp(m_pda_section, "pda_tasks") || !xr_stricmp(m_pda_section, "pda_quests"))
        {
            pda.SetActiveSubdialog("eptTasks");
            bShowPda = true;
        }
        else if (!xr_stricmp(m_pda_section, "pda_fraction_war"))
        {
            pda.SetActiveSubdialog("eptFractionWar");
            bShowPda = true;
        }
        else if (!xr_stricmp(m_pda_section, "pda_statistics"))
        {
            pda.SetActiveSubdialog("eptStatistics");
            bShowPda = true;
        }
        else if (!xr_stricmp(m_pda_section, "pda_ranking"))
        {
            pda.SetActiveSubdialog(ShadowOfChernobylMode ? "eptStalkersRanking" : "eptRanking");
            bShowPda = true;
        }
        else if (!xr_stricmp(m_pda_section, "pda_logs"))
        {
            pda.SetActiveSubdialog("eptLogs");
            bShowPda = true;
        }
        else if (!xr_stricmp(m_pda_section, "pda_contacts")) // SOC
        {
            pda.Show_ContactsWnd(true);
            bShowPda = true;
        }
        else if (!xr_stricmp(m_pda_section, "pda_diary")) // SOC
        {
            pda.SetActiveSubdialog("eptDiary");
            bShowPda = true;
        }
        else if (!xr_stricmp(m_pda_section, "pda_encyclopedia")) // SOC
        {
            pda.SetActiveSubdialog("eptEncyclopedia");
            bShowPda = true;
        }
        else if (!xr_stricmp(m_pda_section, "pda_show_second_task_wnd"))
        {
            pda.Show_SecondTaskWnd(true);
            bShowPda = true;
        }

        if ((!pda.IsShown() && bShowPda) || (pda.IsShown() && !bShowPda))
        {
            isTimeDilatedInPDA = TimeDilator()->GetModeEnability(UITimeDilator::Pda);
            TimeDilator()->SetModeEnability(UITimeDilator::Pda, false);
            pda.ShowOrHideDialog(true);
        }
    }
}

bool CUISequenceSimpleItem::Stop(bool bForce)
{
    if (!m_flags.test(etiCanBeStopped) && !bForce)
        return false;

    if (m_UIWindow->GetParent() == m_owner->MainWnd()) // started??
        m_owner->MainWnd()->DetachChild(m_UIWindow);

    m_sound.stop();

    if (m_flags.test(etiNeedPauseOn) && !m_flags.test(etiStoredPauseState))
        Device.Pause(FALSE, TRUE, FALSE, "simpleitem_stop");

    if (m_flags.test(etiNeedPauseOff) && m_flags.test(etiStoredPauseState))
        Device.Pause(TRUE, TRUE, FALSE, "simpleitem_stop");

    if (m_flags.test(etiNeedPauseSound))
        Device.Pause(FALSE, FALSE, TRUE, "simpleitem_stop");

    if (g_pGameLevel)
    {
        CUIGameSP* ui_game_sp = smart_cast<CUIGameSP*>(CurrentGameUI());
        if (ui_game_sp && ui_game_sp->GetPdaMenu().IsShown())
        {
            ui_game_sp->GetPdaMenu().HideDialog();
            TimeDilator()->SetModeEnability(UITimeDilator::Pda, isTimeDilatedInPDA);
        }
    }
    inherited::Stop();
    return true;
}

void CUISequenceSimpleItem::OnKeyboardPress(int dik)
{
    if (!m_flags.test(etiCanBeStopped))
    {
        VERIFY(m_continue_action_guard != kNOTBINDED);
        if (m_continue_action_guard == kNOTBINDED)
            m_flags.set(etiCanBeStopped, TRUE); // not binded action :(

        else if (m_continue_action_guard == kLASTACTION || IsBinded(m_continue_action_guard, dik))
            m_flags.set(etiCanBeStopped, TRUE); // match key
    }

    for (u32 idx = 0; idx < m_actions.size(); ++idx)
    {
        SActionItem& itm = m_actions[idx];
        bool b = IsBinded(itm.m_action, dik);
        if (b)
        {
            luabind::functor<void> functor_to_call;
            [[maybe_unused]] bool functor_exists = GEnv.ScriptEngine->functor(itm.m_functor.c_str(), functor_to_call);
            THROW3(functor_exists, "Cannot find script function described in tutorial item ", itm.m_functor.c_str());
            functor_to_call();

            if (itm.m_bfinalize)
            {
                m_flags.set(etiCanBeStopped, TRUE);
                m_stop_lua_functions.clear();
                Stop();
            }
        }
    }
}

void CUISequenceSimpleItem::OnMousePress(int btn)
{
    OnKeyboardPress(btn);
}

void CUISequenceSimpleItem::OnControllerPress(int key)
{
    OnKeyboardPress(key);
}
