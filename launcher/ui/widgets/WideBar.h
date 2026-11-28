#pragma once

#include <QAction>
#include <QMap>
#include <QMenu>
#include <QToolBar>

class WideBar : public QToolBar {
    Q_OBJECT
    // Why: so we can enable / disable alt shortcuts in toolbuttons
    // with toolbuttons using setDefaultAction, theres no alt shortcuts
    Q_PROPERTY(bool useDefaultAction MEMBER m_use_default_action)

   public:
    explicit WideBar(const QString& title, QWidget* parent = nullptr);
    explicit WideBar(QWidget* parent = nullptr);
    ~WideBar() override = default;

    void addAction(QAction* action);
    void addSeparator();

    void insertSpacer(QAction* action);
    QAction* insertSeparator(QAction* before);
    void insertActionBefore(QAction* before, QAction* action);
    void insertActionAfter(QAction* after, QAction* action);
    QAction* insertWidgetBefore(QAction* before, QWidget* widget);

    /**
     * 按「源 QAction」控制工具栏条目（只动工具栏，不动菜单项与快捷键）。
     *
     * 为什么需要：工具栏里每个条目其实是 addWidget 出来的 QWidgetAction，包裹在
     * ActionButton 里；直接拿 QAction 调 QToolBar::removeAction / insertAction 找不到它，
     * 会悄悄退化成「在末尾追加一个原生按钮」（2026-11-28 的「编辑」按钮变样就是这么来的）。
     */
    void setEntryVisible(QAction* action, bool visible);
    /// 只改工具栏按钮上的文字；菜单项仍是 QAction 自己的文本
    void setEntryText(QAction* action, const QString& text);
    /// 把条目挪到所有动作条目的最前面（头像/地图卡片那种插入的 widget 不受影响）
    void moveEntryToFront(QAction* action);

    QMenu* createContextMenu(QWidget* parent = nullptr, const QString& title = QString());

    void removeAction(QAction* action);

   private:
    struct BarEntry {
        enum class Type { None, Action, Separator, Spacer } type = Type::None;
        QAction* bar_action = nullptr;
        QAction* menu_action = nullptr;
        /// 只有 Type::Action 有：包裹 QAction 的那个 QToolButton
        QWidget* widget = nullptr;
    };

    auto getMatching(QAction* act) -> QList<BarEntry>::iterator;

   private:
    QList<BarEntry> m_entries;

    bool m_use_default_action = false;
};
