#ifndef NODEMANAGER_H
#define NODEMANAGER_H

#include <QObject>
#include <QString>
#include <QProcess>

class QTimer;

class NodeManager : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool running READ isRunning NOTIFY runningChanged)
    Q_PROPERTY(bool reindexing READ reindexing NOTIFY reindexChanged)
    Q_PROPERTY(QString reindexProgress READ reindexProgress NOTIFY reindexChanged)
    Q_PROPERTY(QString startupError READ startupError NOTIFY startupErrorChanged)
    Q_PROPERTY(bool reindexRequired READ reindexRequired NOTIFY startupErrorChanged)

public:
    explicit NodeManager(QObject *parent = nullptr);
    ~NodeManager() override;

    bool startNode(bool reindex = false);
    bool setDataDir(const QString &dir);
    bool isRunning() const;
    bool reindexing() const { return m_reindexing || m_reindexPending; }
    QString reindexProgress() const { return m_reindexProgress; }
    QString startupError() const { return m_startupError; }
    bool reindexRequired() const { return m_reindexRequired; }
    Q_INVOKABLE void requestReindex();
    void rpcBecameReady();
    QString nodePath() const { return m_nodePath; }
    QString dataDir() const { return m_dataDir; }

    /// Async graceful shutdown: qbitx-cli stop, wait for natural exit, then signal completion.
    Q_INVOKABLE void requestGracefulShutdown();

signals:
    void runningChanged();
    void reindexChanged();
    void startupErrorChanged();
    void nodeStarting();
    void nodeStarted();
    void nodeError(const QString &message);
    void nodeStopped();
    void nodeOutput(const QString &line);
    void gracefulShutdownFinished();

private slots:
    void onProcessStarted();
    void onProcessFinished(int exitCode, QProcess::ExitStatus status);
    void onProcessErrorOccurred(QProcess::ProcessError error);
    void onReadyReadStdout();
    void onReadyReadStderr();
    void flushOutputSummary();
    void onCliStopFinished(int exitCode, QProcess::ExitStatus status);
    void onNodeExitAfterStop(int exitCode, QProcess::ExitStatus status);
    void onGracefulExitTimeout();
    void onTerminateTimeout();

private:
    static QString defaultDataDir();
    static QStringList candidateBinaryPaths();
    static QString findNodeBinary();
    void setStartupError(const QString &message, bool reindexRequired = false);
    void drainChannel(QByteArray *buffer, const QByteArray &chunk, bool isStderr);
    void handleLine(const QString &text, bool isStderr);
    void logDataDirPersistenceState() const;
    void beginWaitingForNodeExit();
    void useTerminateFallback();
    void useKillFallback();
    void completeGracefulShutdown();
    void stopNodeBlocking();

    static constexpr int CLI_STOP_TIMEOUT_MS = 30000;
    static constexpr int NODE_GRACEFUL_EXIT_MS = 120000;
    static constexpr int TERMINATE_TIMEOUT_MS = 15000;
    static constexpr int KILL_TIMEOUT_MS = 5000;

    QProcess *m_process;
    QProcess *m_stopCliProcess;
    QString m_dataDir;
    QString m_nodePath;
    QString m_startupError;
    QString m_startupDiagnostic;
    QString m_reindexProgress;
    bool m_reindexRequired{false};
    bool m_reindexSuggested{false};
    bool m_reindexing{false};
    bool m_reindexPending{false};
    bool m_lastExitClean{false};
    QByteArray m_stdoutBuf;
    QByteArray m_stderrBuf;
    bool m_startedEmitted;
    bool m_stopRequested;
    bool m_shutdownInProgress;
    bool m_shutdownCompleted;
    bool m_debugNodeOutput;
    int m_stdoutLinesSinceSummary;
    int m_stderrLinesSinceSummary;
    QTimer *m_outputSummaryTimer;
    QTimer *m_gracefulExitTimer;
    QTimer *m_terminateTimer;
};

#endif // NODEMANAGER_H
