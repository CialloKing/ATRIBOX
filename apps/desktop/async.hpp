#pragma once

#include <QFutureWatcher>
#include <QThreadPool>
#include <QtConcurrentRun>

// 后台工作只捕获值。窗口关闭时由 Qt 断开回调，UI 线程不等待网络超时。
template <class Work, class Done>
void RunAsync(QObject& owner, Work work, Done done, QThreadPool* pool = QThreadPool::globalInstance())
{
    using Watcher = QFutureWatcher<std::invoke_result_t<Work>>;
    auto* watcher = new Watcher(&owner);
    QObject::connect(watcher, &Watcher::finished, &owner,
                     [watcher, done]
                     {
                         watcher->deleteLater();
                         done(watcher->result());
                     });
    watcher->setFuture(QtConcurrent::run(pool, std::move(work)));
}
