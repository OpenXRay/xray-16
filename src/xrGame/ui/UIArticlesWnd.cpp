#include "StdAfx.h"
#include "UIArticlesWnd.h"
#include "UIXmlInit.h"
#include "UIHelper.h"
#include "UIInventoryUtilities.h"
#include "xrUICore/Static/UIStatic.h"
#include "xrUICore/Static/UIAnimatedStatic.h"
#include "xrUICore/ScrollView/UIScrollView.h"
#include "xrUICore/Windows/UIFrameWindow.h"
#include "xrUICore/Windows/UIFrameLineWnd.h"
#include "encyclopedia_article.h"
#include "game_news.h"
#include "alife_registry_wrappers.h"
#include "Actor.h"

#include <functional>

constexpr pcstr ENCYCLOPEDIA_XML = "encyclopedia.xml";

namespace
{
// Clickable line of the articles tree
class CUIArticleIdxItem final : public CUIStatic
{
    std::function<void()> m_on_click;

public:
    CUIArticleIdxItem(std::function<void()>&& on_click)
        : CUIStatic("Article index item"), m_on_click(std::move(on_click)) {}

    bool OnMouseDown(int mouse_btn) override
    {
        if (mouse_btn == MOUSE_1 && m_on_click)
        {
            m_on_click();
            return true;
        }
        return CUIStatic::OnMouseDown(mouse_btn);
    }
};

void CreateStatics(CUIXml& xml, pcstr name, CUIWindow* parent)
{
    const auto count = xml.GetNodesNum(xml.GetRoot(), name);
    for (size_t i = 0; i < count; ++i)
        std::ignore = UIHelper::CreateStatic(xml, name, int(i), parent, false);
}

shared_str ArticleName(const shared_str& article_id, shared_str* group = nullptr)
{
    CEncyclopediaArticle article;
    article.Load(article_id);
    if (group)
        *group = article.data()->group;
    return article.data()->name;
}
} // namespace

CUIArticlesWnd::CUIArticlesWnd(EMode mode) : CUIWindow("CUIArticlesWnd"), m_mode(mode) {}

bool CUIArticlesWnd::Init()
{
    CUIXml xml;
    if (!xml.Load(CONFIG_PATH, UI_PATH, UI_PATH_DEFAULT, ENCYCLOPEDIA_XML, false))
        return false;

    CUIXmlInit::InitWindow(xml, "main_wnd", 0, this);

    // Left side (named "right" in xml): articles index
    CUIFrameWindow* idx_frame = UIHelper::CreateFrameWindow(xml, "right_frame_window", this);
    CreateStatics(xml, "right_auto_static", idx_frame);
    if (CUIFrameLineWnd* header = UIHelper::CreateFrameLine(xml, "right_frame_line", idx_frame, false))
    {
        CUIStatic* title = UIHelper::CreateStatic(xml, "right_frame_line:title", header, false);
        if (title && m_mode == eDiary)
            title->SetTextST("pda_btn_journal");

        if (xml.NavigateToNode("a_static"))
        {
            auto* anim = xr_new<CUIAnimatedStatic>();
            anim->SetAutoDelete(true);
            header->AttachChild(anim);
            CUIXmlInit::InitAnimatedStatic(xml, "a_static", 0, anim);
        }
    }
    m_idx_list = UIHelper::CreateScrollView(xml, "idx_list", idx_frame);
    m_item_height = xml.ReadAttribFlt("idx_list", 0, "item_height", m_item_height);

    // Right side (named "left" in xml): selected article
    CUIFrameWindow* info_frame = UIHelper::CreateFrameWindow(xml, "left_frame_window", this);
    CreateStatics(xml, "left_auto_static", info_frame);
    if (CUIFrameLineWnd* header = UIHelper::CreateFrameLine(xml, "left_frame_line", info_frame, false))
        std::ignore = UIHelper::CreateStatic(xml, "left_frame_line:title", header, false);
    m_info_list = UIHelper::CreateScrollView(xml, "info_list", info_frame);
    m_article_header = UIHelper::CreateStatic(xml, "article_header_static", info_frame, false);

    CUIXmlInit::InitFont(xml, "tree_root_font", 0, m_group_color, m_group_font);
    CUIXmlInit::InitFont(xml, "tree_item_font", 0, m_item_color, m_item_font);
    return true;
}

void CUIArticlesWnd::Show(bool status)
{
    inherited::Show(status);
    if (status)
        Reload();
}

void CUIArticlesWnd::Update()
{
    inherited::Update();
    if (!Actor())
        return;

    const size_t articles = Actor()->encyclopedia_registry->registry().objects().size();
    const size_t news = m_mode == eDiary ? Actor()->game_news_registry->registry().objects().size() : 0;
    if (articles != m_articles_count || news != m_news_count)
        Reload();
}

bool CUIArticlesWnd::IsArticleOfMode(const ARTICLE_DATA& article) const
{
    if (m_mode == eEncyclopedia)
        return article.article_type == ARTICLE_DATA::eEncyclopediaArticle;
    return article.article_type == ARTICLE_DATA::eJournalArticle;
}

void CUIArticlesWnd::Reload()
{
    if (!Actor())
        return;
    Rebuild();
    FillList();
}

void CUIArticlesWnd::Rebuild()
{
    m_root = {};

    const ARTICLE_VECTOR& articles = Actor()->encyclopedia_registry->registry().objects();
    m_articles_count = articles.size();
    for (const ARTICLE_DATA& article : articles)
    {
        if (!IsArticleOfMode(article))
            continue;

        shared_str group;
        Entry entry;
        entry.article_id = article.article_id;
        entry.name = ArticleName(article.article_id, &group);

        // Group is a path like "enc_zone/enc_anomalies"
        Node* node = &m_root;
        string256 part;
        const int parts = _GetItemCount(group.c_str(), '/');
        for (int i = 0; i < parts; ++i)
        {
            _GetItem(group.c_str(), i, part, '/');
            node = &node->groups[part];
        }
        node->entries.emplace_back(std::move(entry));
    }

    m_news_count = 0;
    if (m_mode == eDiary)
    {
        const GAME_NEWS_VECTOR& news = Actor()->game_news_registry->registry().objects();
        m_news_count = news.size();
        Node& news_node = m_root.groups["pda_btn_news"];
        // Newest first
        for (u32 i = u32(news.size()); i-- > 0;)
        {
            const GAME_NEWS_DATA& data = news[i];
            const auto time = InventoryUtilities::GetTimeAsString(data.receive_time, InventoryUtilities::etpTimeToMinutes);
            string256 name;
            xr_sprintf(name, "%s %s", time.c_str(), StringTable().translate(data.news_caption).c_str());

            Entry entry;
            entry.news_idx = i;
            entry.name = name;
            news_node.entries.emplace_back(std::move(entry));
        }
    }
}

void CUIArticlesWnd::FillList()
{
    m_idx_list->Clear();
    AddNode(m_root, "", 0);
}

void CUIArticlesWnd::AddNode(const Node& node, const shared_str& path, int depth)
{
    const float indent = 10.0f * depth;

    for (const auto& [name, child] : node.groups)
    {
        string512 child_path;
        xr_sprintf(child_path, "%s/%s", path.c_str(), name.c_str());
        const shared_str child_id = child_path;
        const bool expanded = m_expanded.count(child_id) != 0;

        auto* item = xr_new<CUIArticleIdxItem>([this, child_id] { ToggleGroup(child_id); });
        item->SetWndSize({ m_idx_list->GetDesiredChildWidth() - indent, m_item_height });
        item->SetWndPos({ indent, 0.0f });
        item->SetFont(m_group_font);
        item->SetTextColor(m_group_color);
        string256 text;
        xr_sprintf(text, "%s %s", expanded ? "-" : "+", StringTable().translate(name).c_str());
        item->SetText(text);
        m_idx_list->AddWindow(item, true);

        if (expanded)
            AddNode(child, child_id, depth + 1);
    }

    for (const Entry& entry : node.entries)
    {
        auto* item = xr_new<CUIArticleIdxItem>([this, entry] { ShowEntry(entry); });
        item->SetWndSize({ m_idx_list->GetDesiredChildWidth() - indent - 10.0f, m_item_height });
        item->SetWndPos({ indent + 10.0f, 0.0f });
        item->SetFont(m_item_font);
        item->SetTextColor(m_item_color);
        if (entry.article_id.size())
            item->SetTextST(entry.name.c_str());
        else
            item->SetText(entry.name.c_str());
        m_idx_list->AddWindow(item, true);
    }
}

void CUIArticlesWnd::ToggleGroup(const shared_str& path)
{
    if (!m_expanded.erase(path))
        m_expanded.insert(path);
    FillList();
}

CUIStatic* CUIArticlesWnd::AddText(pcstr text, CGameFont* font, u32 color, bool translate)
{
    auto* item = xr_new<CUIStatic>("Article text");
    item->SetWndSize({ m_info_list->GetDesiredChildWidth(), 10.0f });
    item->SetFont(font);
    item->SetTextColor(color);
    item->SetTextComplexMode(true);
    if (translate)
        item->SetTextST(text);
    else
        item->SetText(text);
    item->AdjustHeightToText();
    m_info_list->AddWindow(item, true);
    return item;
}

void CUIArticlesWnd::ShowEntry(const Entry& entry)
{
    m_info_list->Clear();

    if (entry.article_id.size())
    {
        CEncyclopediaArticle article;
        article.Load(entry.article_id);
        SArticleData* data = article.data();

        if (m_article_header)
            m_article_header->SetTextST(data->name.c_str());

        if (data->image.GetShader() && data->image.GetShader()->inited())
        {
            const Frect& r = data->image.GetTextureRect();
            auto* image = xr_new<CUIStatic>("Article image");
            image->SetShader(data->image.GetShader());
            image->SetTextureRect(r);
            image->SetWndSize({ r.width(), r.height() });
            image->TextureOn();
            m_info_list->AddWindow(image, true);
        }
        AddText(data->text.c_str(), m_item_font, m_item_color, true);

        // Mark as read
        for (ARTICLE_DATA& a : Actor()->encyclopedia_registry->registry().objects())
        {
            if (a.article_id == entry.article_id)
                a.readed = true;
        }
    }
    else
    {
        const GAME_NEWS_VECTOR& news = Actor()->game_news_registry->registry().objects();
        if (entry.news_idx >= news.size())
            return;
        const GAME_NEWS_DATA& data = news[entry.news_idx];

        if (m_article_header)
            m_article_header->SetTextST(data.news_caption.c_str());

        if (data.texture_name.size())
        {
            auto* image = xr_new<CUIStatic>("News image");
            if (image->InitTexture(data.texture_name.c_str(), false))
            {
                image->SetTextureRect(data.tex_rect);
                image->SetWndSize({ data.tex_rect.width(), data.tex_rect.height() });
                image->SetStretchTexture(true);
                image->TextureOn();
                m_info_list->AddWindow(image, true);
            }
            else
                xr_delete(image);
        }

        // Numeric date like PDA clock: ShoC has no month names in string table
        const auto time = InventoryUtilities::GetTimeAsString(data.receive_time, InventoryUtilities::etpTimeToMinutes);
        const auto date = InventoryUtilities::GetDateAsString(data.receive_time, InventoryUtilities::edpDateToDay, '/', true);
        string128 when;
        xr_sprintf(when, "%s %s", time.c_str(), date.c_str());
        AddText(when, m_item_font, m_group_color, false);
        AddText(data.news_text.c_str(), m_item_font, m_item_color, true);
    }
    m_info_list->ScrollToBegin();
}
