#include "WideBar.h"

#include <QContextMenuEvent>
#include <QCryptographicHash>
#include <QToolButton>

#include <algorithm>

class ActionButton : public QToolButton {
    Q_OBJECT
   public:
    ActionButton(QAction* action, QWidget* parent = nullptr, bool use_default_action = false)
        : QToolButton(parent), m_action(action), m_use_default_action(use_default_action)
    {
        setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Preferred);
        setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        // workaround for breeze and breeze forks
        setProperty("_kde_toolButton_alignment", Qt::AlignLeft);

        if (m_use_default_action) {
            setDefaultAction(action);
        } else {
            connect(this, &ActionButton::clicked, action, &QAction::trigger);
        }
        connect(action, &QAction::changed, this, &ActionButton::actionChanged);

        actionChanged();
    };
   public slots:
    void actionChanged()
    {
        setEnabled(m_action->isEnabled());
        // better pop up mode
        if (m_action->menu()) {
            setPopupMode(QToolButton::MenuButtonPopup);
        }
        if (!m_use_default_action) {
            setMenu(m_action->menu());
            setChecked(m_action->isChecked());
            setCheckable(m_action->isCheckable());
            setText(m_textOverride.isEmpty() ? m_action->text() : m_textOverride);
            setIcon(m_action->icon());
            setToolTip(m_action->toolTip());
            setHidden(!m_action->isVisible());
        }
        setFocusPolicy(Qt::NoFocus);
    }

    /// 只改按钮上的文字（菜单项仍用 QAction 自己的文本）；清空则回到跟随 QAction
    void setTextOverride(const QString& text)
    {
        m_textOverride = text;
        actionChanged();
    }

   private:
    QAction* m_action;
    bool m_use_default_action;
    QString m_textOverride;
};

WideBar::WideBar(const QString& title, QWidget* parent) : QToolBar(title, parent)
{
    setFloatable(false);
    setMovable(false);
}

WideBar::WideBar(QWidget* parent) : QToolBar(parent)
{
    setFloatable(false);
    setMovable(false);
}

void WideBar::addAction(QAction* action)
{
    auto* button = new ActionButton(action, this, m_use_default_action);
    BarEntry entry;
    entry.bar_action = addWidget(button);
    entry.menu_action = action;
    entry.widget = button;
    entry.type = BarEntry::Type::Action;

    m_entries.push_back(entry);
}

void WideBar::addSeparator()
{
    BarEntry entry;
    entry.bar_action = QToolBar::addSeparator();
    entry.type = BarEntry::Type::Separator;

    m_entries.push_back(entry);
}

auto WideBar::getMatching(QAction* act) -> QList<BarEntry>::iterator
{
    auto iter = std::ranges::find_if(m_entries, [act](const BarEntry& entry) { return entry.menu_action == act; });

    return iter;
}

void WideBar::insertActionBefore(QAction* before, QAction* action)
{
    auto iter = getMatching(before);
    if (iter == m_entries.end())
        return;

    auto* button = new ActionButton(action, this, m_use_default_action);
    BarEntry entry;
    entry.bar_action = insertWidget(iter->bar_action, button);
    entry.menu_action = action;
    entry.widget = button;
    entry.type = BarEntry::Type::Action;

    m_entries.insert(iter, entry);
}

void WideBar::insertActionAfter(QAction* after, QAction* action)
{
    auto iter = getMatching(after);
    if (iter == m_entries.end())
        return;

    iter++;
    // the action to insert after is present
    // however, the element after it isn't valid
    if (iter == m_entries.end()) {
        // append the action instead of inserting it
        addAction(action);
        return;
    }

    auto* button = new ActionButton(action, this, m_use_default_action);
    BarEntry entry;
    entry.bar_action = insertWidget(iter->bar_action, button);
    entry.menu_action = action;
    entry.widget = button;
    entry.type = BarEntry::Type::Action;

    m_entries.insert(iter, entry);
}

QAction* WideBar::insertWidgetBefore(QAction* before, QWidget* widget)
{
    auto iter = getMatching(before);
    if (iter == m_entries.end())
        return nullptr;

    return insertWidget(iter->bar_action, widget);
}

void WideBar::insertSpacer(QAction* action)
{
    auto iter = getMatching(action);
    if (iter == m_entries.end())
        return;

    auto* spacer = new QWidget();
    spacer->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);

    BarEntry entry;
    entry.bar_action = insertWidget(iter->bar_action, spacer);
    entry.type = BarEntry::Type::Spacer;
    m_entries.insert(iter, entry);
}

QAction* WideBar::insertSeparator(QAction* before)
{
    auto iter = getMatching(before);
    if (iter == m_entries.end())
        return nullptr;

    BarEntry entry;
    entry.bar_action = QToolBar::insertSeparator(iter->bar_action);
    entry.menu_action = entry.bar_action;
    entry.type = BarEntry::Type::Separator;

    m_entries.insert(iter, entry);
    return entry.bar_action;
}

QMenu* WideBar::createContextMenu(QWidget* parent, const QString& title)
{
    auto* contextMenu = new QMenu(title, parent);
    for (auto& item : m_entries) {
        switch (item.type) {
            default:
            case BarEntry::Type::None:
                break;
            case BarEntry::Type::Separator:
            case BarEntry::Type::Spacer:
                contextMenu->addSeparator();
                break;
            case BarEntry::Type::Action:
                contextMenu->addAction(item.menu_action);
                break;
        }
    }
    return contextMenu;
}

void WideBar::setEntryVisible(QAction* action, bool visible)
{
    auto iter = getMatching(action);
    if (iter == m_entries.end() || iter->bar_action == nullptr)
        return;
    // 藏的是包裹用的 QWidgetAction：直接藏里面的按钮会被 QToolBar 从布局里摘掉
    iter->bar_action->setVisible(visible);
}

void WideBar::setEntryText(QAction* action, const QString& text)
{
    auto iter = getMatching(action);
    if (iter == m_entries.end())
        return;
    if (auto* button = qobject_cast<ActionButton*>(iter->widget))
        button->setTextOverride(text);
}

void WideBar::moveEntryToFront(QAction* action)
{
    auto iter = getMatching(action);
    if (iter == m_entries.end() || iter->type != BarEntry::Type::Action)
        return;
    if (iter == m_entries.begin())
        return;

    const BarEntry entry = *iter;
    m_entries.erase(iter);

    QToolBar::removeAction(entry.bar_action);

    // 插到第一个「动作」条目之前：头像、地图卡片是 insertWidget 进来的，不在 m_entries 里，
    // 这样挪完仍然排在它们下面
    QAction* before = nullptr;
    for (const auto& candidate : m_entries) {
        if (candidate.type == BarEntry::Type::Action && candidate.bar_action != nullptr) {
            before = candidate.bar_action;
            break;
        }
    }
    if (before != nullptr)
        QToolBar::insertAction(before, entry.bar_action);
    else
        QToolBar::addAction(entry.bar_action);

    if (entry.widget != nullptr)
        entry.widget->setVisible(entry.bar_action->isVisible());

    m_entries.prepend(entry);
}

void WideBar::removeAction(QAction* action)
{
    auto iter = getMatching(action);
    if (iter == m_entries.end())
        return;

    iter->bar_action->setVisible(false);
    removeAction(iter->bar_action);
    m_entries.erase(iter);
}

#include "WideBar.moc"
