#pragma once

#include <algorithm>
#include <string_view>
#include <vector>

namespace engine
{

class IPlugin
{
public:
    virtual ~IPlugin() = default;

    [[nodiscard]] virtual std::string_view Name() const noexcept = 0;

    virtual void Attach() {}

    virtual void Detach() {}

    virtual void BeforeFrame() {}

    virtual void AfterFrame() {}

    virtual void DrawUI() {}
};

class CPluginRegistry
{
public:
    void Register(IPlugin& plugin)
    {
        if (std::ranges::find(m_plugins, &plugin) == m_plugins.end())
        {
            m_plugins.push_back(&plugin);
        }
    }

    void AttachAll()
    {
        for (IPlugin* plugin : m_plugins)
        {
            plugin->Attach();
        }
    }

    void DetachAll()
    {
        for (auto it = m_plugins.rbegin(); it != m_plugins.rend(); ++it)
        {
            (*it)->Detach();
        }
    }

    void BeforeFrameAll()
    {
        for (IPlugin* plugin : m_plugins)
        {
            plugin->BeforeFrame();
        }
    }

    void AfterFrameAll()
    {
        for (IPlugin* plugin : m_plugins)
        {
            plugin->AfterFrame();
        }
    }

    void DrawUIAll()
    {
        for (IPlugin* plugin : m_plugins)
        {
            plugin->DrawUI();
        }
    }

    [[nodiscard]] std::size_t Size() const noexcept { return m_plugins.size(); }

private:
    std::vector<IPlugin*> m_plugins;
};

} // namespace engine
