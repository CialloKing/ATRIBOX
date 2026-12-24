#pragma once

#include <QDialog>
#include <QDir>
#include <QDragEnterEvent>
#include <QFileInfo>
#include <QLineEdit>
#include <QMimeData>

// 拖放只预填路径，扫描或关联仍由用户确认。不能向文件管理器报告移动文件。
class PathDialog final : public QDialog
{
    using Filter = bool (*)(const QFileInfo&);

  public:
    using QDialog::QDialog;

    QLineEdit path;

    void EnablePathDrops(Filter filter = nullptr)
    {
        filter_ = filter;
        setAcceptDrops(true);
        // 让窗口接收文件，避免版本等输入框把 URL 当作文本插入。
        for (auto* edit : findChildren<QLineEdit*>())
        {
            edit->setAcceptDrops(false);
        }
    }

  private:
    QString AcceptPath(QDropEvent* event) const
    {
        const auto urls = event->mimeData()->urls();
        if (!path.isEnabled() || !event->possibleActions().testFlag(Qt::CopyAction) || urls.size() != 1 ||
            !urls.front().isLocalFile())
        {
            return {};
        }
        const QFileInfo file(urls.front().toLocalFile());
        if (!file.isAbsolute() || (filter_ && !filter_(file)))
        {
            return {};
        }
        event->setDropAction(Qt::CopyAction);
        event->accept();
        return file.filePath();
    }

    void dragEnterEvent(QDragEnterEvent* event) override
    {
        AcceptPath(event);
    }

    void dropEvent(QDropEvent* event) override
    {
        const auto file = AcceptPath(event);
        if (!file.isEmpty())
        {
            path.setText(QDir::toNativeSeparators(file));
        }
    }

    Filter filter_ = nullptr;
};
