import QtQuick
import DriveLink.Style

// Both panels' two columns of cards: `main` takes the room `side` leaves.
Row {
    id: row

    property alias main: mainColumn.data
    property alias side: sideColumn.data

    spacing: Theme.space24

    Column {
        id: mainColumn
        width: row.width - sideColumn.width - row.spacing
        spacing: Theme.space24
    }
    Column {
        id: sideColumn
        width: Math.max(300, Math.min(420, row.width * 0.32))
        spacing: Theme.space24
    }
}
