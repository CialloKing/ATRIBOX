#pragma once

#include <QDialog>
#include <QDir>
#include <QDragEnterEvent>
#include <QFileInfo>
#include <QLineEdit>
#include <QMimeData>

#include <functional>

// 拖放只预填路径，扫描或关联仍由用户确认。不能向文件管理器报告移动文件。
class PathDialog final : public QDialog
{
    using Filter = bool (*)(const QFileInfo&);

  public:
    using QDialog::QDialog;

    QLineEdit path;
    // 只有扫描清单能接收多项，关联安装实例仍要求单个程序。
    std::function<void(const QStringList&)> pathsDropped;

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
    QStringList AcceptPaths(QDropEvent* event) const
    {
        const auto urls = event->mimeData()->urls();
        if (!path.isEnabled() || !event->possibleActions().testFlag(Qt::CopyAction) || urls.isEmpty() ||
            (!pathsDropped && urls.size() != 1))
        {
            return {};
        }
        QStringList files;
        for (const auto& url : urls)
        {
            const QFileInfo file(url.toLocalFile());
            if (!url.isLocalFile() || !file.isAbsolute() || (filter_ && !filter_(file)))
            {
                return {};
            }
            files.append(file.filePath());
        }
        event->setDropAction(Qt::CopyAction);
        event->accept();
        return files;
    }

    void dragEnterEvent(QDragEnterEvent* event) override
    {
        AcceptPaths(event);
    }

    void dropEvent(QDropEvent* event) override
    {
        const auto files = AcceptPaths(event);
        if (files.isEmpty())
        {
            return;
        }
        if (pathsDropped)
        {
            pathsDropped(files);
        }
        else
        {
            path.setText(QDir::toNativeSeparators(files.first()));
        }
    }

    Filter filter_ = nullptr;
};
