// TEMPORARY (ci_gate G2): put before startAndHold() by repeat.py build crash.
#include <QProcess>
static void g2Stuck(LocalConnection &c,qint64 vdev,const char *where) {
    const auto s=c.snapshot();
    qWarning("G2STUCK %s: ready %d loading %d step %d closing %d reconnecting %d linkLost %d armEnabled %d arming %d blocked '%s' error '%s' aux status %d update blocked '%s'",where,
        c.ready(),c.loading(),c.loadStep(),c.closing(),c.reconnecting(),c.linkLost(),c.armEnabled(),c.arming(),qPrintable(c.armBlockedReason()),
        qPrintable(c.lastError()["text"].toString()),c.auxUpdateStatus()?int(c.auxUpdateStatus()->state):-1,qPrintable(c.auxControllers()["updateBlocked"].toString()));
    if(s) {
        qWarning("G2STUCK snapshot connected %d ready %d reloading %d generation %llu status %d flags %x",s->connected,s->ready,s->reloading,(unsigned long long)s->generation,
            s->status?int(s->status->arm_state):-1,s->status?unsigned(s->status->flags):0U);
        for(const auto &d:s->diagnostics) {qWarning("G2STUCK diag source %u instance %u code %u state %u count %u",unsigned(d.source),unsigned(d.instance),unsigned(d.code),unsigned(d.state),unsigned(d.count));}
    }
    // Qt's gdb.exe starts the real one without keeping quotes: no spaces in an argument.
    QFile script("g2-gdb-"+QString::number(QCoreApplication::applicationPid())+".txt");
    if(script.open(QIODevice::WriteOnly)) {script.write("set pagination off\nthread apply all bt 30\n");script.close();}
    for(const qint64 pid:{QCoreApplication::applicationPid(),vdev}) {
        QProcess gdb;gdb.setProcessChannelMode(QProcess::MergedChannels);
        gdb.start("C:/Qt/Tools/mingw1310_64/bin/gdb.exe",{"-batch","-p",QString::number(pid),"-x",script.fileName()});
        gdb.waitForFinished(90000);qWarning("G2STACKS %s\n%s",pid==vdev?"vdev":"test",gdb.readAll().constData());
    }
}
