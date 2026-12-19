#pragma once
// The two shapes of the backend's flat list models, without Q_OBJECT: QML
// reads them through QAbstractItemModel and their role names. A row class
// adds its own Role enum, data() and roleNames().
#include <QAbstractListModel>
#include <vector>

namespace drivelink::gui {
// Rows the model owns and replaces on reset.
template<class R> class ListRows : public QAbstractListModel {
public:
    using Row=R;
    explicit ListRows(QObject *parent=nullptr) : QAbstractListModel(parent) {}
    int rowCount(const QModelIndex &p={}) const override {return p.isValid()?0:int(m_rows.size());}
protected:
    std::vector<Row> m_rows;
};

// Rows that live in a view object (Tune, Manual command), which resets and
// updates them; the row class only presents them.
template<class View> class ViewRows : public QAbstractListModel {
public:
    explicit ViewRows(View &view) : m_view(view) {}
protected:
    friend View;
    View &m_view;
};
} // namespace drivelink::gui
