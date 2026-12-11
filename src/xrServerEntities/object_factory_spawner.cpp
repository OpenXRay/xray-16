#include "StdAfx.h"

#include "xrEngine/editor_helper.h"

#include "object_factory.h"
#include "object_factory_spawner.h"

#include "alife_smart_terrain_registry.h"

#include <algorithm>
#include <cctype>

extern CSE_Abstract* CALifeSimulator__spawn_item2(CALifeSimulator* self,
    pcstr section, const Fvector& position, u32 level_vertex_id,
    GameGraph::_GRAPH_ID game_vertex_id, ALife::_OBJECT_ID id_parent);

namespace
{
void AppendUTF8(xr_string& out, u32 cp)
{
    if (cp < 0x80u)
    {
        out.push_back(static_cast<char>(cp));
    }
    else if (cp < 0x800u)
    {
        out.push_back(static_cast<char>(0xC0u | (cp >> 6)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    }
    else if (cp < 0x10000u)
    {
        out.push_back(static_cast<char>(0xE0u | (cp >> 12)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    }
    else if (cp <= 0x10FFFFu)
    {
        out.push_back(static_cast<char>(0xF0u | (cp >> 18)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 12) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    }
}

bool IsValidUTF8(pcstr in)
{
    const auto* p = reinterpret_cast<const u8*>(in);
    while (*p)
    {
        if (*p < 0x80u)
        {
            ++p;
        }
        else if ((*p & 0xE0u) == 0xC0u)
        {
            if ((p[1] & 0xC0u) != 0x80u || *p < 0xC2u)
                return false;
            p += 2;
        }
        else if ((*p & 0xF0u) == 0xE0u)
        {
            if ((p[1] & 0xC0u) != 0x80u || (p[2] & 0xC0u) != 0x80u)
                return false;
            p += 3;
        }
        else if ((*p & 0xF8u) == 0xF0u && *p <= 0xF4u)
        {
            if ((p[1] & 0xC0u) != 0x80u || (p[2] & 0xC0u) != 0x80u || (p[3] & 0xC0u) != 0x80u)
                return false;
            p += 4;
        }
        else
        {
            return false;
        }
    }
    return true;
}

bool IsCyrillicLanguage()
{
    const shared_str lang = StringTable().GetCurrentLanguage();
    if (!lang.size())
        return false;
    return xr_stricmp(lang.c_str(), "rus") == 0
        || xr_stricmp(lang.c_str(), "ukr") == 0
        || xr_stricmp(lang.c_str(), "bel") == 0
        || xr_stricmp(lang.c_str(), "bul") == 0;
}

xr_string GameTextToUTF8(pcstr in, bool cyrillic)
{
    if (!in || !in[0])
        return {};
    if (IsValidUTF8(in))
        return in;

    static constexpr u16 kCp1251_80_BF[64] = {
        0x0402, 0x0403, 0x201A, 0x0453, 0x201E, 0x2026, 0x2020, 0x2021,
        0x20AC, 0x2030, 0x0409, 0x2039, 0x040A, 0x040C, 0x040B, 0x040F,
        0x0452, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014,
        0x0020, 0x2122, 0x0459, 0x203A, 0x045A, 0x045C, 0x045B, 0x045F,
        0x00A0, 0x040E, 0x045E, 0x0408, 0x00A4, 0x0490, 0x00A6, 0x00A7,
        0x0401, 0x00A9, 0x0404, 0x00AB, 0x00AC, 0x00AD, 0x00AE, 0x0407,
        0x00B0, 0x00B1, 0x0406, 0x0456, 0x0491, 0x00B5, 0x00B6, 0x00B7,
        0x0451, 0x2116, 0x0454, 0x00BB, 0x0458, 0x0405, 0x0455, 0x0457,
    };
    static constexpr u16 kCp1252_80_9F[32] = {
        0x20AC, 0x0020, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021,
        0x02C6, 0x2030, 0x0160, 0x2039, 0x0152, 0x0020, 0x017D, 0x0020,
        0x0020, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014,
        0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0x0020, 0x017E, 0x0178,
    };

    xr_string out;
    out.reserve(xr_strlen(in) * 2);
    for (const auto* p = reinterpret_cast<const u8*>(in); *p; ++p)
    {
        const u8 b = *p;
        u32 cp = b;
        if (b >= 0x80u)
        {
            if (cyrillic)
                cp = (b < 0xC0u) ? kCp1251_80_BF[b - 0x80u] : (0x0410u + (b - 0xC0u));
            else if (b < 0xA0u)
                cp = kCp1252_80_9F[b - 0x80u];
        }
        AppendUTF8(out, cp);
    }
    return out;
}

xr_string ToLowerAscii(const xr_string& src)
{
    xr_string out;
    out.reserve(src.size());
    for (char c : src)
        out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    return out;
}

bool MatchesFilter(const xr_string& searchKey, const xr_string& filterLower)
{
    if (filterLower.empty())
        return true;
    return searchKey.find(filterLower) != xr_string::npos;
}

xr_string ResolveDisplayName(const CInifile::Sect* section, bool cyrillic)
{
    if (cpcstr inv_name = pSettings->read_if_exists<pcstr>(section->Name.c_str(), "inv_name", nullptr))
    {
        const auto translated = StringTable().translate(inv_name);
        if (translated.size())
            return GameTextToUTF8(translated.c_str(), cyrillic);
    }
    if (cpcstr character_profile = pSettings->read_if_exists<pcstr>(section->Name.c_str(), "character_profile", nullptr))
    {
        if (CSpecificCharacter::GetById(character_profile, true))
        {
            CSpecificCharacter character;
            character.Load(character_profile);
            cpcstr character_name = character.Name();
            if (character_name[0] && !strstr(character_name, "GENERATE_NAME"))
            {
                const auto translated = StringTable().translate(character_name);
                if (translated.size())
                    return GameTextToUTF8(translated.c_str(), cyrillic);
            }
        }
    }
    return section->Name.c_str();
}

bool IsWeaponCategory(xray::SpawnCategory category)
{
    using xray::SpawnCategory;
    return category >= SpawnCategory::WeaponsPistols && category <= SpawnCategory::WeaponsExplosives;
}
} // namespace

void CObjectFactory::init_spawn_data()
{
    using namespace xray;

    for (auto& list : m_spawner_sections)
        list.clear();
    m_spawner_names_resolved = false;

    for (CInifile::Sect* section : pSettings->sections())
    {
        const auto& name = section->Name;
        if (name.empty())
            continue;

        if (!section->line_exist("class"))
            continue;

        const auto clsid = pSettings->r_clsid(name, "class");
        if (!item(clsid, true))
            continue;

        const auto kind    = pSettings->read_if_exists<pcstr>(name, "kind", nullptr);
        const auto wpclass = pSettings->read_if_exists<pcstr>(name, "weapon_class", nullptr);

        SpawnCategory category = try_detect_spawn_category(kind, wpclass, clsid);

        if (category >= SpawnCategory::Artefacts && category <= SpawnCategory::WeaponsMiscellaneous)
        {
            const auto width = pSettings->read_if_exists<u32>(name, "inv_grid_width", 0);
            const auto height = pSettings->read_if_exists<u32>(name, "inv_grid_height", 0);

            if (width == 0 && height == 0) // ban fake items
                category = SpawnCategory::Unknown;
            else if (pSettings->read_if_exists<bool>(name, "quest_item", false))
                category = SpawnCategory::ItemsQuest;
        }

        if (category >= SpawnCategory::WeaponsAmmo && category <= SpawnCategory::WeaponsExplosives)
        {
            cpcstr parent_section = pSettings->read_if_exists<pcstr>(name, "parent_section", name.c_str());
            if (parent_section != name)
                category = SpawnCategory::Unknown;
        }
        else if (category == SpawnCategory::SquadsStalkers)
        {
            category = SpawnCategory::Unknown;

            xr_string temp;
            cpcstr npc        = pSettings->read_if_exists<pcstr>(name, "npc", nullptr);
            cpcstr npc_random = pSettings->read_if_exists<pcstr>(name, "npc_random", "");
            _GetItem(npc ? npc : npc_random, 0, temp);

            if (!temp.empty() && pSettings->line_exist(temp.c_str(), "class"))
            {
                const auto npc_clsid    = pSettings->r_clsid(temp.c_str(), "class");
                const auto npc_kind     = pSettings->read_if_exists<pcstr>(temp.c_str(), "kind", nullptr);
                const auto npc_category = try_detect_spawn_category(npc_kind, nullptr, npc_clsid);

                if (npc_category == SpawnCategory::CreaturesStalkers)
                    category = SpawnCategory::SquadsStalkers;
                else if (npc_category == SpawnCategory::CreaturesMutants)
                    category = SpawnCategory::SquadsMutants;
            }
        }
        else if (category == SpawnCategory::Vehicles || category == SpawnCategory::Physics)
        {
            if (!section->line_exist("visual"))
                category = SpawnCategory::Unknown;
        }

        if (category == SpawnCategory::Unknown)
            continue;

        SpawnEntry entry;
        entry.section = section;
        entry.display_name = name.c_str();
        entry.search_key = ToLowerAscii(entry.display_name);
        m_spawner_sections[static_cast<size_t>(category)].emplace_back(std::move(entry));
    }

    for (auto& list : m_spawner_sections)
    {
        std::sort(list.begin(), list.end(), [](const SpawnEntry& a, const SpawnEntry& b)
        {
            return xr_strcmp(a.section->Name.c_str(), b.section->Name.c_str()) < 0;
        });
    }
}

void CObjectFactory::resolve_spawn_display_names()
{
    if (m_spawner_names_resolved)
        return;

    const bool cyrillic = IsCyrillicLanguage();
    for (auto& list : m_spawner_sections)
    {
        for (SpawnEntry& entry : list)
        {
            entry.display_name = ResolveDisplayName(entry.section, cyrillic);
            entry.search_key = ToLowerAscii(xr_string(entry.section->Name.c_str()) + " " + entry.display_name);
        }
    }
    m_spawner_names_resolved = true;
}

static void print_ini_values(const CInifile::Sect* section, std::initializer_list<pcstr> list_of_interest = {})
{
    if (ImGui::BeginTable("section values", 3))
    {
        for (cpcstr name : list_of_interest)
        {
            if (!pSettings->line_exist(section->Name, name))
                continue;
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            ImGui::Text("%s", name);
            ImGui::TableSetColumnIndex(1);
            ImGui::Text("=");
            ImGui::TableSetColumnIndex(2);
            cpcstr value = pSettings->r_string(section->Name, name);
            ImGui::Text("%s", value ? value : "");
        }
        if (std::empty(list_of_interest))
        {
            for (const auto& [name, value] : section->Data)
            {
                ImGui::TableNextRow();
                ImGui::TableSetColumnIndex(0);
                ImGui::Text("%s", name.c_str());
                ImGui::TableSetColumnIndex(1);
                ImGui::Text("=");
                ImGui::TableSetColumnIndex(2);
                ImGui::Text("%s", !value.empty() ? value.c_str() : "");
            }
        }
        ImGui::EndTable();
    }
}

static void print_npc(const CInifile::Sect* section)
{
    print_ini_values(section,
    {
        "$spawn",
        "character_profile",
        "spec_rank",
        "community",
        "story_id",
        "custom_data",
    });
}

static void print_sim_squad_scripted(const CInifile::Sect* section)
{
    print_ini_values(section,
    {
        "faction",
        "behaviour",
        "common",
        "relationship",
        "sympathy",
        "invulnerability",
        "spawn_point",
        "target_smart",
        "target_random_smart",
        "on_death",
        "item_on_all",
        "rush",
        "idle_time",
        "show_spot",
        "always_walk",
        "always_arrived",
        "npc_in_squad",
        "npc",
        "npc_random",
        "story_id",
    });
}

void CObjectFactory::on_tool_frame()
{
    using namespace xray;

#ifdef MASTER_GOLD
    extern int g_debug_utils;
    if (!g_debug_utils)
        return;
#endif

    if (!get_open_state())
        return;

    resolve_spawn_display_names();

    if (!ImGui::GetCurrentContext())
        ImGui::SetCurrentContext(Device.GetImGuiContext());

    ImGui::SetNextWindowSize(ImVec2(960.f, 600.f), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin(tool_name(), &get_open_state(), get_default_window_flags() & ~ImGuiWindowFlags_MenuBar))
    {
        ImGui::End();
        return;
    }

    enum class Spawn : u8
    {
        ToInventory,
        NearActor,
        OnSmart,
    };

    pcstr spawn_section{};
    SpawnCategory spawn_section_category{ SpawnCategory::Unknown };

    static bool category_initialized = false;
    static auto spawn_category{ SpawnCategory::WeaponsRifles };
    static int  spawn_amount{ 1 };
    static bool spawn_with_ammo{ true };
    static bool search_all{ false };
    static char filter_buf[128] = {};
    static Spawn where_to_spawn{ Spawn::ToInventory };

    static const GameGraph::SLevel* selected_level{};
    static const CSE_ALifeSmartZone* selected_smart{};

    if (!category_initialized)
    {
        category_initialized = true;
        if (m_spawner_sections[static_cast<size_t>(spawn_category)].empty())
        {
            for (u8 i = 0; i < CATEGORIES_COUNT; ++i)
            {
                if (!m_spawner_sections[i].empty())
                {
                    spawn_category = static_cast<SpawnCategory>(i);
                    break;
                }
            }
        }
    }

    // Top search bar
    ImGui::SetNextItemWidth(260.f);
    ImGui::InputTextWithHint("##spawner_filter", "Search name or section...", filter_buf, sizeof(filter_buf));
    ImGui::SameLine();
    if (filter_buf[0] && ImGui::Button("Clear"))
        filter_buf[0] = '\0';
    if (filter_buf[0])
        ImGui::SameLine();
    ImGui::Checkbox("All categories", &search_all);
    ImGui::SameLine();
    ImGui::Checkbox("+ Ammo", &spawn_with_ammo);
    imgui::ItemHelp("When spawning a weapon, also spawn 2 boxes of its primary ammo.");
    if (!g_pGameLevel)
    {
        ImGui::SameLine();
        ImGui::TextColored(ImVec4(1.0f, 0.7f, 0.3f, 1.0f), "(Load a level to spawn)");
    }
    ImGui::Separator();

    const xr_string filter_lower = ToLowerAscii(filter_buf);

    auto window_size = ImGui::GetContentRegionAvail();
    ImGuiWindowFlags window_flags = ImGuiWindowFlags_MenuBar;
    ImGuiChildFlags child_flags = ImGuiChildFlags_AlwaysUseWindowPadding | ImGuiChildFlags_NavFlattened;

    // 1. Display available items categories
    if (ImGui::BeginChild("Spawn categories", { 0, window_size.y }, child_flags | ImGuiChildFlags_AutoResizeX, window_flags))
    {
        if (ImGui::BeginMenuBar())
        {
            ImGui::Text("Spawn categories");
            ImGui::EndMenuBar();
        }

        for (u8 i = 0; i < CATEGORIES_COUNT; ++i)
        {
            if (m_spawner_sections[i].empty())
                continue;

            const auto category = static_cast<SpawnCategory>(i);
            cpcstr name = spawn_category_to_text(category);

            if (ImGui::Selectable(name, !search_all && category == spawn_category))
            {
                spawn_category = category;
                search_all = false;
            }
        }
    }
    window_size = ImGui::GetWindowSize(); // order dependent, don't move this line anywhere
    ImGui::EndChild();
    ImGui::SameLine();

    window_size.x = std::max(window_size.x, ImGui::GetContentRegionAvail().x / 3.0f);

    struct FilteredRef
    {
        const SpawnEntry* entry;
        SpawnCategory category;
    };
    xr_vector<FilteredRef> visible_entries;

    auto collect_category = [&](SpawnCategory cat)
    {
        const auto& list = m_spawner_sections[static_cast<size_t>(cat)];
        for (const SpawnEntry& entry : list)
        {
            if (MatchesFilter(entry.search_key, filter_lower))
                visible_entries.push_back({ &entry, cat });
        }
    };

    if (search_all)
    {
        for (u8 i = 0; i < CATEGORIES_COUNT; ++i)
            collect_category(static_cast<SpawnCategory>(i));
    }
    else
    {
        collect_category(spawn_category);
    }

    auto draw_item_popup_and_tooltip = [](const SpawnEntry& entry, SpawnCategory cat)
    {
        const CInifile::Sect* section = entry.section;

        ImGui::SetNextWindowSizeConstraints({}, { 600.f, 738.f });
        if (ImGui::BeginPopupContextItem())
        {
            ImGui::Text("[%s]", section->Name.c_str());
            print_ini_values(section);
            ImGui::EndPopup();
        }

        ImGui::SetNextWindowSizeConstraints({}, { 600.f, 738.f });
        if (ImGui::BeginItemTooltip())
        {
            if (entry.display_name != section->Name.c_str())
                ImGui::Text("%s", entry.display_name.c_str());
            ImGui::Text("[%s]", section->Name.c_str());

            switch (cat)
            {
            case SpawnCategory::CreaturesStalkers:
            case SpawnCategory::CreaturesMutants:
                print_npc(section);
                break;
            case SpawnCategory::SquadsStalkers:
            case SpawnCategory::SquadsMutants:
                print_sim_squad_scripted(section);
                break;
            default:
                break;
            }

            ImGui::BeginDisabled();
            ImGui::Spacing();
            ImGui::Text("Right-click to see all config values.");
            ImGui::EndDisabled();
            ImGui::EndTooltip();
        }
    };

    // 2. Display the list of items available for spawning
    if (ImGui::BeginChild("Sections list", window_size, child_flags, window_flags))
    {
        enum DisplayMode : int
        {
            DisplayGameNames,
            DisplayLTXSections,
        };
        static int display_mode = DisplayGameNames;

        if (ImGui::BeginMenuBar())
        {
            ImGui::Text("Available: %zu", visible_entries.size());

            constexpr pcstr styles[] =
            {
                "Game",
                "LTX",
            };

            ImGui::SetNextItemWidth(ImGui::CalcTextSize(" Game ").x); // shrink to minimal
            imgui::Selector("", display_mode, styles, std::size(styles),
                            "Left-click on the item in this list to spawn it.\n"
                            "You can also select between displaying game names or ltx sections by using a switch.");
            ImGui::EndMenuBar();
        }

        for (const FilteredRef& itemRef : visible_entries)
        {
            const SpawnEntry& entry = *itemRef.entry;
            const CInifile::Sect* section = entry.section;
            cpcstr label = (display_mode == DisplayGameNames) ? entry.display_name.c_str() : section->Name.c_str();

            ImGui::PushID(section->Name.c_str());
            if (ImGui::Button(label))
            {
                spawn_section = section->Name.c_str();
                spawn_section_category = itemRef.category;
            }
            draw_item_popup_and_tooltip(entry, itemRef.category);
            ImGui::PopID();
        }
    }
    ImGui::EndChild();
    ImGui::SameLine();
    window_size = ImGui::GetContentRegionAvail();

    // 3. Display spawn options
    if (ImGui::BeginChild("Spawn", window_size, child_flags, window_flags))
    {
        // 3.1. Draw the header options
        if (ImGui::BeginMenuBar())
        {
            ImGui::Text("Spawn");

            ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 12.f);

            ImGui::SetNextItemWidth(ImGui::CalcTextSize("100").x); // shrink to minimal
            ImGui::DragInt("##spawn_amount", &spawn_amount, 0.5f, 1, 100);

            ImGui::PopStyleVar();

            ImGuiTabBarFlags tab_bar_flags = ImGuiTabBarFlags_None;
            if (ImGui::BeginTabBar("Where to spawn", tab_bar_flags))
            {
                if (ImGui::BeginTabItem("to inventory"))
                {
                    where_to_spawn = Spawn::ToInventory;
                    ImGui::EndTabItem();
                }
                if (ImGui::BeginTabItem("near player"))
                {
                    where_to_spawn = Spawn::NearActor;
                    ImGui::EndTabItem();
                }
                if (ImGui::BeginTabItem("on smart"))
                {
                    where_to_spawn = Spawn::OnSmart;
                    ImGui::EndTabItem();
                }
                ImGui::EndTabBar();
            }

            imgui::ItemHelp("Select the amount of items to spawn and where you want to spawn them.");
            ImGui::EndMenuBar();
        }

        switch (where_to_spawn)
        {
        case Spawn::NearActor:
        case Spawn::ToInventory:
        {
            const auto tex = InventoryUtilities::GetEquipmentIconsShader()->GetImGuiTextureId();
            if (tex.texture && tex.size.x > 0.f && tex.size.y > 0.f)
            {
                ImGui::PushStyleColor(ImGuiCol_Button, 0);
                const float panel_right = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
                const float spacing_x = ImGui::GetStyle().ItemSpacing.x;
                bool has_prev = false;

                for (const FilteredRef& itemRef : visible_entries)
                {
                    const SpawnEntry& entry = *itemRef.entry;
                    const CInifile::Sect* section = entry.section;

                    const float w = pSettings->read_if_exists<float>(section->Name, "inv_grid_width", 0.f) * INV_GRID_WIDTH;
                    const float h = pSettings->read_if_exists<float>(section->Name, "inv_grid_height", 0.f) * INV_GRID_HEIGHT;
                    const float gx = pSettings->read_if_exists<float>(section->Name, "inv_grid_x", -1.f);
                    const float gy = pSettings->read_if_exists<float>(section->Name, "inv_grid_y", -1.f);

                    if (fis_zero(w) || fis_zero(h) || gx < 0.f || gy < 0.f)
                        continue;

                    const float x = gx * INV_GRID_WIDTH;
                    const float y = gy * INV_GRID_HEIGHT;

                    if (has_prev)
                    {
                        const float next_x = ImGui::GetItemRectMax().x + spacing_x + w + ImGui::GetStyle().FramePadding.x * 2.f;
                        if (next_x < panel_right)
                            ImGui::SameLine();
                    }

                    ImGui::PushID(section->Name.c_str());
                    const bool spawn = ImGui::ImageButton("##icon", tex.texture, { w, h },
                        { x / tex.size.x, y / tex.size.y }, { (x + w) / tex.size.x, (y + h) / tex.size.y });
                    if (spawn)
                    {
                        spawn_section = section->Name.c_str();
                        spawn_section_category = itemRef.category;
                    }
                    draw_item_popup_and_tooltip(entry, itemRef.category);
                    ImGui::PopID();
                    has_prev = true;
                }
                ImGui::PopStyleColor();
            }
            break;
        }
        case Spawn::OnSmart:
        {
            auto* alife = ai().get_alife();
            const auto* game_graph = ai().get_game_graph();

            if (!alife || !game_graph)
            {
                ImGui::TextWrapped("A-Life should be loaded for this spawn method to work.");
                break;
            }

            // Get current level using the level graph, if nothing selected
            if (!selected_level && ai().get_level_graph())
            {
                selected_level = &game_graph->header().level(ai().level_graph().level_id());
            }

            // Display levels list
            if (ImGui::BeginCombo("Level", selected_level ? selected_level->name().c_str() : ""))
            {
                for (const auto& [_, level] : game_graph->header().levels())
                {
                    if (ImGui::Selectable(level.name().c_str(), &level == selected_level))
                        selected_level = &level;
                }
                ImGui::EndCombo();
            }

            // Select nearest to camera smart, if nothing selected
            if (!selected_smart)
            {
                const auto& smarts = alife->smart_terrains().objects();
                const auto it = std::min_element(smarts.begin(), smarts.end(), [](const auto& left, const auto& right)
                {
                    if (!left.second->m_bOnline)
                        return false;

                    const float d1 = left.second->Position().distance_to_sqr(Device.vCameraPosition);
                    const float d2 = right.second->Position().distance_to_sqr(Device.vCameraPosition);
                    return d1 < d2;
                });
                if (it != smarts.end() && it->second->m_bOnline)
                    selected_smart = it->second;
            }
            // Re-select smart terrain if we just changed the selected level
            else if (selected_level && game_graph->vertex(selected_smart->m_tGraphID)->level_id() != selected_level->id())
            {
                selected_smart = nullptr;
                for (const auto& [_, smart] : alife->smart_terrains().objects())
                {
                    const auto* game_vertex = game_graph->vertex(smart->m_tGraphID);
                    if (game_vertex->level_id() == selected_level->id())
                    {
                        selected_smart = smart;
                        break;
                    }
                }
            }

            // Display smart list
            if (selected_level && ImGui::BeginCombo("Smart", selected_smart ? selected_smart->name_replace() : ""))
            {
                for (const auto& [_, smart] : alife->smart_terrains().objects())
                {
                    const auto* game_vertex = game_graph->vertex(smart->m_tGraphID);
                    if (game_vertex->level_id() != selected_level->id())
                        continue;
                    if (ImGui::Selectable(smart->name_replace(), smart == selected_smart))
                        selected_smart = smart;
                }
                ImGui::EndCombo();
            }
            break;
        }
        } // switch (where_to_spawn)

        if (!search_all && (spawn_category == SpawnCategory::SquadsStalkers || spawn_category == SpawnCategory::SquadsMutants))
        {
            ImGui::TextWrapped("Squads are not supported for spawning right now.");
        }
    }
    ImGui::EndChild();

    // Finita la comedia.
    if (spawn_section && g_pGameLevel)
    {
        auto entity = Level().CurrentViewEntity();
        if (!entity)
            entity = Level().CurrentControlEntity();

        Fvector pos{};
        u32  level_vertex_id = u32(-1);
        auto game_vertex_id  = GameGraph::_GRAPH_ID(-1);
        auto parent_id       = ALife::_OBJECT_ID(-1);

        switch (where_to_spawn)
        {
        case Spawn::ToInventory:
            if (entity && spawn_section_category <= SpawnCategory::WeaponsMiscellaneous)
                parent_id = entity->ID();
            [[fallthrough]];

        case Spawn::NearActor:
            if (entity)
            {
                pos = entity->Position();
                level_vertex_id = entity->ai_location().level_vertex_id();
                game_vertex_id = entity->ai_location().game_vertex_id();
            }
            else if (ai().get_level_graph() && ai().get_cross_table())
            {
                pos = Device.vCameraPosition;
                level_vertex_id = ai().level_graph().vertex_id(pos);
                game_vertex_id = ai().cross_table().vertex(level_vertex_id).game_vertex_id();
            }
            break;

        case Spawn::OnSmart:
            if (selected_smart)
            {
                pos = selected_smart->Position();
                level_vertex_id = selected_smart->m_tNodeID;
                game_vertex_id = selected_smart->m_tGraphID;
            }
            break;
        }

        auto* alife = const_cast<CALifeSimulator*>(ai().get_alife());

        auto spawn_one = [&](pcstr section_to_spawn, SpawnCategory cat)
        {
            if (cat == SpawnCategory::SquadsStalkers || cat == SpawnCategory::SquadsMutants)
                return;

            if (!alife || cat == SpawnCategory::CreaturesPhantoms)
            {
                auto* abstract = Level().spawn_item(section_to_spawn, pos, level_vertex_id, parent_id, true);
                if (!abstract)
                    return;

                if (auto* anomaly = abstract->cast_anomalous_zone())
                {
                    CShapeData::shape_def shape
                    {
                        .type = CShapeData::cfSphere,
                        .data = { Fsphere{ .P = {}, .R = 3.0f } },
                    };
                    anomaly->assign_shapes(&shape, 1);
                }

                NET_Packet P;
                abstract->Spawn_Write(P, TRUE);
                Level().Send(P, net_flags(TRUE));
                F_entity_Destroy(abstract);
            }
            else if (level_vertex_id != u32(-1) && game_vertex_id != GameGraph::_GRAPH_ID(-1))
            {
                auto* abstract = CALifeSimulator__spawn_item2(alife, section_to_spawn, pos,
                                                             level_vertex_id, game_vertex_id, parent_id);

                if (auto* anomaly = abstract ? abstract->cast_anomalous_zone() : nullptr)
                {
                    CShapeData::shape_def shape
                    {
                        .type = CShapeData::cfSphere,
                        .data = { Fsphere{ .P = {}, .R = 3.0f } },
                    };
                    anomaly->assign_shapes(&shape, 1);
                }
            }
        };

        for (int i = 0; i < spawn_amount; i++)
            spawn_one(spawn_section, spawn_section_category);

        if (spawn_with_ammo && IsWeaponCategory(spawn_section_category) && pSettings->line_exist(spawn_section, "ammo_class"))
        {
            cpcstr ammo_classes = pSettings->r_string(spawn_section, "ammo_class");
            if (ammo_classes && ammo_classes[0])
            {
                xr_string primary_ammo;
                _GetItem(ammo_classes, 0, primary_ammo);
                if (!primary_ammo.empty() && pSettings->section_exist(primary_ammo.c_str()))
                {
                    for (int i = 0; i < 2; i++)
                        spawn_one(primary_ammo.c_str(), SpawnCategory::WeaponsAmmo);
                }
            }
        }
    }

    ImGui::End();
}
