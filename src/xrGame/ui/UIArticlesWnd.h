#pragma once

// ShoC style PDA encyclopedia and diary windows (encyclopedia.xml):
// collapsible tree of articles on the left, selected article on the right

#include "xrUICore/Windows/UIWindow.h"
#include "encyclopedia_article_defs.h"

class CUIStatic;
class CUIScrollView;
class CGameFont;

class CUIArticlesWnd final : public CUIWindow
{
    using inherited = CUIWindow;

public:
    enum EMode
    {
        eEncyclopedia,
        eDiary, // journal articles and news
    };

private:
    struct Entry
    {
        shared_str article_id; // empty for news
        u32 news_idx{ u32(-1) };
        shared_str name;
    };

    struct Node
    {
        xr_map<shared_str, Node> groups;
        xr_vector<Entry> entries;
    };

    EMode m_mode;
    CUIScrollView* m_idx_list{};
    CUIScrollView* m_info_list{};
    CUIStatic* m_article_header{};

    CGameFont* m_group_font{};
    u32 m_group_color{};
    CGameFont* m_item_font{};
    u32 m_item_color{};
    float m_item_height{ 20.0f };

    Node m_root;
    xr_set<shared_str> m_expanded;
    size_t m_articles_count{ size_t(-1) };
    size_t m_news_count{ size_t(-1) };

public:
    CUIArticlesWnd(EMode mode);

    bool Init();
    void Reload();

    void Show(bool status) override;
    void Update() override;

    void ToggleGroup(const shared_str& path);
    void ShowEntry(const Entry& entry);

    pcstr GetDebugType() override { return "CUIArticlesWnd"; }

private:
    void Rebuild();
    void FillList();
    void AddNode(const Node& node, const shared_str& path, int depth);
    CUIStatic* AddText(pcstr text, CGameFont* font, u32 color, bool translate);
    bool IsArticleOfMode(const ARTICLE_DATA& article) const;
};
