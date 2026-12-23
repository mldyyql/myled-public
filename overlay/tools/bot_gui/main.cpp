// Trade Bot Qt GUI (PKHeX-inspired editor for the bot's party repository).
// Uses only Gen 3 data (tools/poke_*.tsv, generated from the game sources).
// The Pokemon builder itself stays in tools/trade_bot.exe.
#include <QApplication>
#include <QCoreApplication>
#include <QWidget>
#include <QComboBox>
#include <QLineEdit>
#include <QCheckBox>
#include <QPushButton>
#include <QPlainTextEdit>
#include <QProcess>
#include <QFileDialog>
#include <QFile>
#include <QFileInfo>
#include <QByteArray>
#include <QDir>
#include <QCompleter>
#include <QRegularExpression>
#include <QMessageBox>
#include <QLabel>
#include <QGridLayout>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QGroupBox>
#include <QCloseEvent>
#include <QScrollBar>
#include <QProcessEnvironment>
#include <QTimer>
#include <QSpinBox>
#include <QListWidget>
#include <QStackedWidget>
#include <QFrame>
#include <QVector>
#include <QDateTime>
#include <QPixmap>
#include <QHash>
#include <QMouseEvent>
#include <QDrag>
#include <QMimeData>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QDragLeaveEvent>
#include <QSignalBlocker>
#include <QFontMetrics>
#include <QList>
#include <QContextMenuEvent>
#include <QMenu>

#include <functional>
#include <vector>

struct SpeciesInfo
{
    int id = 0;
    QString ident, display, displayZh;
    int growth = 0;
    QString type1, type2;
    int base[6] = {0}; // UI order: HP, Atk, Def, SpA, SpD, Spe
    QString ability1 = "NONE", ability2 = "NONE";
    int gender = 0; // 0..254; 255 genderless
    int catchRate = 0, expYield = 0;
    QString egg1, egg2;
    int eggCycles = 0, friendship = 70;
    int ev[6] = {0}; // UI order
};

struct MoveInfo
{
    int id = 0;
    QString ident, display, displayZh, type;
    int power = 0, accuracy = 0, pp = 0;
};

struct ItemInfo
{
    int id = 0;
    QString ident, display, displayZh;
};

struct AbilityInfo
{
    int id = 0;
    QString ident, display, displayZh;
};

struct MonSlot
{
    bool enabled = false;
    QString species;
    QString level;
    QString nature;
    bool shiny = false;
    QString ivs; // bot order: HP,Atk,Def,Speed,SpA,SpD
    QString evs;
    QString moves; // comma separated idents
    QString item;  // numeric id
    QString nick;
    QString ot;
    QString otid;
    int ability = 0;
    int friendship = 70;
    int language = 2;
    int otGender = 0;
    int ball = 4;
};

static MonSlot DefaultSlot()
{
    MonSlot s;
    s.species = "TREECKO";
    s.level = "50";
    s.nature = "ADAMANT";
    s.ivs = "31,31,31,31,31,31";
    s.evs = "252,252,4,0,0,0";
    s.moves = "TACKLE";
    s.item = "0";
    s.ot = "AD";
    s.otid = "0x12345678";
    s.ability = 0;
    s.friendship = 70;
    s.language = 2;
    s.otGender = 0;
    s.ball = 4;
    return s;
}

static const int kStorageCap = 30;
static const int kStorageSlots = 29;
static const int kStorageDeleteSlot = 29;
static const int kTradeSwapRecordSize = 104;

static MonSlot EmptySlot()
{
    MonSlot s = DefaultSlot();
    s.enabled = false;
    s.species.clear();
    return s;
}

static QString monSlotMimeType()
{
    return QStringLiteral("application/x-tradebot-slot");
}

/*
 * One clickable/draggable cell in the party row or storage box. It deliberately
 * has no Q_OBJECT: callbacks are plain std::function so the widget can stay a
 * small, self-contained QFrame subclass inside this single-file GUI.
 */
class MonCell : public QFrame
{
public:
    using SlotFn = std::function<void(int, int)>;
    using DropFn = std::function<void(int, int, int, int)>;
    using ContextFn = std::function<void(int, int, const QPoint &)>;

    MonCell(int range, int index, QWidget *parent = nullptr)
        : QFrame(parent), m_range(range), m_index(index)
    {
        setAcceptDrops(true);
        setFixedSize(82, 78);
        setFrameShape(QFrame::NoFrame);

        QVBoxLayout *lay = new QVBoxLayout(this);
        lay->setContentsMargins(3, 2, 3, 2);
        lay->setSpacing(0);

        m_spriteLabel = new QLabel(this);
        m_spriteLabel->setAlignment(Qt::AlignCenter);
        m_spriteLabel->setFixedHeight(46);
        m_nameLabel = new QLabel(this);
        m_nameLabel->setAlignment(Qt::AlignCenter);
        m_nameLabel->setFixedHeight(14);
        m_levelLabel = new QLabel(this);
        m_levelLabel->setAlignment(Qt::AlignCenter);
        m_levelLabel->setFixedHeight(13);

        QFont nameFont = m_nameLabel->font();
        nameFont.setPointSize(8);
        m_nameLabel->setFont(nameFont);
        QFont levelFont = m_levelLabel->font();
        levelFont.setPointSize(7);
        m_levelLabel->setFont(levelFont);

        const QList<QLabel *> labels = { m_spriteLabel, m_nameLabel, m_levelLabel };
        for (QLabel *label : labels)
        {
            label->setAttribute(Qt::WA_TransparentForMouseEvents);
            lay->addWidget(label);
        }

        setSlot(MonSlot(), QString(), QPixmap());
        updateStyle();
    }

    int slotRange() const { return m_range; }
    int slotIndex() const { return m_index; }
    bool isFilled() const { return m_filled; }

    void setClickHandler(SlotFn fn) { m_onClick = fn; }
    void setActivateHandler(SlotFn fn) { m_onActivate = fn; }
    void setDropHandler(DropFn fn) { m_onDrop = fn; }
    void setContextHandler(ContextFn fn) { m_onContext = fn; }

    void setSelected(bool selected)
    {
        if (m_selected == selected)
            return;
        m_selected = selected;
        updateStyle();
    }

    void setSlot(const MonSlot &slot, const QString &displayName, const QPixmap &pix)
    {
        m_deleteCell = false;
        m_filled = slot.enabled && !slot.species.trimmed().isEmpty();
        m_icon = m_filled ? pix : QPixmap();

        if (!m_filled)
        {
            m_spriteLabel->clear();
            m_nameLabel->setText(QStringLiteral("空"));
            m_levelLabel->clear();
            setToolTip(QStringLiteral("%1 %2\n空槽位\n把精灵拖到这里")
                           .arg(m_range == 0 ? QStringLiteral("队伍") : QStringLiteral("仓库"))
                           .arg(m_index));
        }
        else
        {
            if (m_icon.isNull())
                m_spriteLabel->setText(QStringLiteral("?"));
            else
                m_spriteLabel->setPixmap(m_icon);

            const QString name = displayName.isEmpty() ? slot.species : displayName;
            QFontMetrics fm(m_nameLabel->font());
            m_nameLabel->setText(fm.elidedText(name, Qt::ElideRight, 72));
            m_levelLabel->setText(QStringLiteral("Lv.%1%2")
                                      .arg(slot.level)
                                      .arg(slot.shiny ? QStringLiteral(" ★") : QString()));
            setToolTip(QStringLiteral("%1 %2\n%3  Lv.%4%5\n单击选中，拖动移动/交换")
                           .arg(m_range == 0 ? QStringLiteral("队伍") : QStringLiteral("仓库"))
                           .arg(m_index)
                           .arg(name)
                           .arg(slot.level)
                           .arg(slot.shiny ? QStringLiteral(" ★") : QString()));
        }
        updateStyle();
    }

    void setDeleteCell()
    {
        m_deleteCell = true;
        m_filled = false;
        m_selected = false;
        m_icon = QPixmap();
        m_spriteLabel->setText(QStringLiteral("删"));
        m_nameLabel->setText(QStringLiteral("删除"));
        m_levelLabel->setText(QStringLiteral("拖到此处"));
        setToolTip(QStringLiteral("删除格\n把队伍或仓库里的精灵拖到这里删除"));
        updateStyle();
    }

protected:
    void mousePressEvent(QMouseEvent *e) override
    {
        if (e->button() == Qt::LeftButton)
        {
            m_pressed = true;
            m_pressPos = e->position().toPoint();
            e->accept();
            return;
        }
        QFrame::mousePressEvent(e);
    }

    void mouseMoveEvent(QMouseEvent *e) override
    {
        if (m_pressed
            && (e->buttons() & Qt::LeftButton)
            && (e->position().toPoint() - m_pressPos).manhattanLength() >= QApplication::startDragDistance())
        {
            m_pressed = false;
            if (m_filled)
            {
                QDrag *drag = new QDrag(this);
                QMimeData *mime = new QMimeData;
                QByteArray payload = QByteArray::number(m_range);
                payload += ':';
                payload += QByteArray::number(m_index);
                mime->setData(monSlotMimeType(), payload);
                drag->setMimeData(mime);
                if (!m_icon.isNull())
                {
                    QPixmap pm = m_icon.scaled(48, 48, Qt::KeepAspectRatio, Qt::SmoothTransformation);
                    drag->setPixmap(pm);
                    drag->setHotSpot(QPoint(pm.width() / 2, pm.height() / 2));
                }
                drag->exec(Qt::MoveAction);
            }
            e->accept();
            return;
        }
        QFrame::mouseMoveEvent(e);
    }

    void mouseReleaseEvent(QMouseEvent *e) override
    {
        if (e->button() == Qt::LeftButton && m_pressed)
        {
            m_pressed = false;
            if (m_onClick && !m_deleteCell)
                m_onClick(m_range, m_index);
            e->accept();
            return;
        }
        QFrame::mouseReleaseEvent(e);
    }

    void mouseDoubleClickEvent(QMouseEvent *e) override
    {
        if (e->button() == Qt::LeftButton)
        {
            if (m_onActivate && !m_deleteCell)
                m_onActivate(m_range, m_index);
            e->accept();
            return;
        }
        QFrame::mouseDoubleClickEvent(e);
    }

    void contextMenuEvent(QContextMenuEvent *e) override
    {
        if (m_deleteCell)
        {
            e->ignore();
            return;
        }
        if (m_onContext)
        {
            m_onContext(m_range, m_index, e->globalPos());
            e->accept();
            return;
        }
        QFrame::contextMenuEvent(e);
    }

    void dragEnterEvent(QDragEnterEvent *e) override
    {
        if (e->mimeData()->hasFormat(monSlotMimeType()))
        {
            m_dragHover = true;
            updateStyle();
            e->setDropAction(Qt::MoveAction);
            e->accept();
        }
        else
        {
            e->ignore();
        }
    }

    void dragMoveEvent(QDragMoveEvent *e) override
    {
        if (e->mimeData()->hasFormat(monSlotMimeType()))
        {
            e->setDropAction(Qt::MoveAction);
            e->accept();
        }
        else
        {
            e->ignore();
        }
    }

    void dragLeaveEvent(QDragLeaveEvent *e) override
    {
        m_dragHover = false;
        updateStyle();
        QFrame::dragLeaveEvent(e);
    }

    void dropEvent(QDropEvent *e) override
    {
        if (e->mimeData()->hasFormat(monSlotMimeType()))
        {
            QList<QByteArray> parts = e->mimeData()->data(monSlotMimeType()).split(':');
            if (parts.size() == 2)
            {
                bool okFrom = false;
                bool okTo = false;
                int srcRange = parts[0].toInt(&okFrom);
                int srcIndex = parts[1].toInt(&okTo);
                if (okFrom && okTo && m_onDrop)
                    m_onDrop(srcRange, srcIndex, m_range, m_index);
                e->setDropAction(Qt::MoveAction);
                e->accept();
            }
        }
        m_dragHover = false;
        updateStyle();
        if (!e->isAccepted())
            QFrame::dropEvent(e);
    }

private:
    void updateStyle()
    {
        if (m_deleteCell)
        {
            const QString border = m_dragHover ? QStringLiteral("#d93025") : QStringLiteral("#e57373");
            const QString bg = m_dragHover ? QStringLiteral("#fdecea") : QStringLiteral("#fff5f5");
            setStyleSheet(QStringLiteral("QFrame { border: 2px solid %1; border-radius: 6px; background: %2; }")
                              .arg(border, bg));
            m_spriteLabel->setStyleSheet(QStringLiteral("color:#d93025; background:transparent; border:none; font-size:24px; font-weight:bold;"));
            m_nameLabel->setStyleSheet(QStringLiteral("color:#c62828; background:transparent; border:none; font-weight:bold;"));
            m_levelLabel->setStyleSheet(QStringLiteral("color:#c62828; background:transparent; border:none;"));
            return;
        }
        const QString border = m_selected
            ? QStringLiteral("#1a73e8")
            : (m_dragHover ? QStringLiteral("#f59e0b")
                           : (m_filled ? QStringLiteral("#b7bcc2") : QStringLiteral("#d8dce1")));
        const QString bg = m_selected ? QStringLiteral("#e8f0fe")
                                      : (m_filled ? QStringLiteral("#ffffff") : QStringLiteral("#f5f6f8"));
        setStyleSheet(QStringLiteral("QFrame { border: 2px solid %1; border-radius: 6px; background: %2; }")
                          .arg(border, bg));
        const QString fg = m_filled ? QStringLiteral("#202124") : QStringLiteral("#8f949c");
        m_spriteLabel->setStyleSheet(QStringLiteral("color:#60646b; background:transparent; border:none;"));
        m_nameLabel->setStyleSheet(QStringLiteral("color:%1; background:transparent; border:none;").arg(fg));
        m_levelLabel->setStyleSheet(QStringLiteral("color:%1; background:transparent; border:none;").arg(fg));
    }

    int m_range;
    int m_index;
    bool m_filled = false;
    bool m_deleteCell = false;
    bool m_selected = false;
    bool m_dragHover = false;
    bool m_pressed = false;
    QPoint m_pressPos;
    QPixmap m_icon;
    QLabel *m_spriteLabel = nullptr;
    QLabel *m_nameLabel = nullptr;
    QLabel *m_levelLabel = nullptr;
    SlotFn m_onClick;
    SlotFn m_onActivate;
    DropFn m_onDrop;
    ContextFn m_onContext;
};

/* A Pokemon received from the game, decoded from the raw 100-byte struct. */
struct RecvMon
{
    bool valid = false;
    bool checksumOk = false;
    int slot = 0;
    int speciesId = 0;
    unsigned int pid = 0, otId = 0;
    QString nick, otName;
    int language = 0, flags = 0;
    unsigned int exp = 0;
    int heldItem = 0, ppBonuses = 0, friendship = 0;
    int moves[4] = { 0, 0, 0, 0 };
    int pp[4] = { 0, 0, 0, 0 };
    int evs[6] = { 0, 0, 0, 0, 0, 0 }; /* UI order: HP,Atk,Def,SpA,SpD,Spe */
    int ivs[6] = { 0, 0, 0, 0, 0, 0 };
    int abilityNum = 0, isEgg = 0, metLevel = 0, metGame = 0, ball = 0, otGender = 0;
    int pokerus = 0, metLocation = 0;
    int level = 1, nature = 0;
    bool shiny = false;
    unsigned int ribbons = 0;
};

static unsigned short RdU16(const unsigned char *p)
{
    return (unsigned short)(p[0] | (p[1] << 8));
}

static unsigned int RdU32(const unsigned char *p)
{
    return (unsigned int)p[0] | ((unsigned int)p[1] << 8) | ((unsigned int)p[2] << 16) | ((unsigned int)p[3] << 24);
}

static QString DecodeGbaText(const unsigned char *p, int len)
{
    QString out;
    for (int i = 0; i < len; i++)
    {
        unsigned char c = p[i];
        if (c == 0xFF)
            break;
        if (c == 0x00)
            out += ' ';
        else if (c >= 0xBB && c <= 0xD4)
            out += QChar('A' + (c - 0xBB));
        else if (c >= 0xD5 && c <= 0xEE)
            out += QChar('a' + (c - 0xD5));
        else if (c >= 0xA1 && c <= 0xAA)
            out += QChar('0' + (c - 0xA1));
        else if (c == 0xAB)
            out += '!';
        else if (c == 0xAC)
            out += '?';
        else if (c == 0xAD)
            out += '.';
        else if (c == 0xAE)
            out += '-';
        else if (c == 0xBA)
            out += '/';
        else
            out += '?';
    }
    return out;
}

static void DecodeGbaMon(const unsigned char *mon, int slot, RecvMon &out)
{
    static const unsigned char order[24][4] = {
        {0, 1, 2, 3}, {0, 1, 3, 2}, {0, 2, 1, 3}, {0, 3, 1, 2}, {0, 2, 3, 1}, {0, 3, 2, 1},
        {1, 0, 2, 3}, {1, 0, 3, 2}, {2, 0, 1, 3}, {3, 0, 1, 2}, {2, 0, 3, 1}, {3, 0, 2, 1},
        {1, 2, 0, 3}, {1, 3, 0, 2}, {2, 1, 0, 3}, {3, 1, 0, 2}, {2, 3, 0, 1}, {3, 2, 0, 1},
        {1, 2, 3, 0}, {1, 3, 2, 0}, {2, 1, 3, 0}, {3, 1, 2, 0}, {2, 3, 1, 0}, {3, 2, 1, 0},
    };
    out = RecvMon();
    out.slot = slot;
    unsigned int pid = RdU32(mon);
    unsigned int otId = RdU32(mon + 4);
    out.pid = pid;
    out.otId = otId;
    out.nick = DecodeGbaText(mon + 8, 10);
    out.language = mon[18];
    out.flags = mon[19];
    out.otName = DecodeGbaText(mon + 20, 7);
    unsigned short storedCk = RdU16(mon + 28);
    unsigned char sec[48];
    memcpy(sec, mon + 32, 48);
    for (int i = 0; i < 12; i++)
    {
        unsigned int w = RdU32(sec + i * 4) ^ pid ^ otId;
        sec[i * 4] = (unsigned char)(w & 0xFF);
        sec[i * 4 + 1] = (unsigned char)((w >> 8) & 0xFF);
        sec[i * 4 + 2] = (unsigned char)((w >> 16) & 0xFF);
        sec[i * 4 + 3] = (unsigned char)((w >> 24) & 0xFF);
    }
    unsigned int sum = 0;
    for (int i = 0; i < 48; i += 2)
        sum += RdU16(sec + i);
    out.checksumOk = ((sum & 0xFFFF) == storedCk);
    unsigned char sub[4][12];
    int o = pid % 24;
    for (int logical = 0; logical < 4; logical++)
        memcpy(sub[logical], sec + 12 * order[o][logical], 12);
    out.speciesId = RdU16(sub[0]);
    out.heldItem = RdU16(sub[0] + 2);
    out.exp = RdU32(sub[0] + 4);
    out.ppBonuses = sub[0][8];
    out.friendship = sub[0][9];
    for (int i = 0; i < 4; i++)
    {
        out.moves[i] = RdU16(sub[1] + i * 2);
        out.pp[i] = sub[1][8 + i];
    }
    {
        static const int evOrder[6] = { 0, 1, 2, 4, 5, 3 }; /* UI order <- struct order (HP,Atk,Def,Spe,SpA,SpD) */
        for (int i = 0; i < 6; i++)
            out.evs[i] = sub[2][evOrder[i]];
    }
    out.pokerus = sub[3][0];
    out.metLocation = sub[3][1];
    unsigned short origins = RdU16(sub[3] + 2);
    out.metLevel = origins & 0x7F;
    out.metGame = (origins >> 7) & 0xF;
    out.ball = (origins >> 11) & 0xF;
    out.otGender = (origins >> 15) & 1;
    unsigned int ivw = RdU32(sub[3] + 4);
    out.ivs[0] = ivw & 31;
    out.ivs[1] = (ivw >> 5) & 31;
    out.ivs[2] = (ivw >> 10) & 31;
    out.ivs[3] = (ivw >> 20) & 31;
    out.ivs[4] = (ivw >> 25) & 31;
    out.ivs[5] = (ivw >> 15) & 31;
    out.isEgg = (ivw >> 30) & 1;
    out.abilityNum = (ivw >> 31) & 1;
    out.ribbons = RdU32(sub[3] + 8);
    out.valid = (out.speciesId != 0);
}

static const char *sNatures[] = {
    "HARDY", "LONELY", "BRAVE", "ADAMANT", "NAUGHTY",
    "BOLD", "DOCILE", "RELAXED", "IMPISH", "LAX",
    "TIMID", "HASTY", "SERIOUS", "JOLLY", "NAIVE",
    "MODEST", "MILD", "QUIET", "BASHFUL", "RASH",
    "CALM", "GENTLE", "SASSY", "CAREFUL", "QUIRKY",
};

// nature -> (up, down) UI stat indices (0 HP, 1 Atk, 2 Def, 3 SpA, 4 SpD, 5 Spe); -1 = neutral
static const int sNatUp[25] = {
    -1, 1, 1, 1, 1,
    2, -1, 2, 2, 2,
    5, 5, -1, 5, 5,
    3, 3, 3, -1, 3,
    4, 4, 4, 4, -1
};
static const int sNatDown[25] = {
    -1, 2, 5, 3, 4,
    1, -1, 5, 3, 4,
    1, 2, -1, 3, 4,
    1, 2, 5, -1, 4,
    1, 2, 5, 3, -1
};

static const char *sCreatureStatNames[6] = { "HP", "攻击", "防御", "特攻", "特防", "速度" };

static const char *sNatureZh[25] = {
    "勤奋", "孤独", "勇敢", "固执", "顽皮",
    "大胆", "坦率", "悠闲", "淘气", "乐天",
    "胆小", "急躁", "认真", "开朗", "天真",
    "内敛", "慢吞吞", "冷静", "害羞", "马虎",
    "温和", "温顺", "自大", "慎重", "浮躁"
};

static QString NatureDisplay(int i)
{
    QString s = QString::fromUtf8("%1 (%2)").arg(QString::fromUtf8(sNatureZh[i])).arg(QString::fromUtf8(sNatures[i]));
    if (sNatUp[i] >= 0)
        s += QString::fromUtf8("  %1↑ %2↓").arg(QString::fromUtf8(sCreatureStatNames[sNatUp[i]])).arg(QString::fromUtf8(sCreatureStatNames[sNatDown[i]]));
    else
        s += QString::fromUtf8("  无加成");
    return s;
}

static QString TypeNameZh(const QString &t)
{
    static const struct { const char *en; const char *zh; } map[] = {
        { "NORMAL", "一般" }, { "FIGHTING", "格斗" }, { "FLYING", "飞行" },
        { "POISON", "毒" }, { "GROUND", "地面" }, { "ROCK", "岩石" },
        { "BUG", "虫" }, { "GHOST", "幽灵" }, { "STEEL", "钢" },
        { "MYSTERY", "???" }, { "FIRE", "火" }, { "WATER", "水" },
        { "GRASS", "草" }, { "ELECTRIC", "电" }, { "PSYCHIC", "超能力" },
        { "ICE", "冰" }, { "DRAGON", "龙" }, { "DARK", "恶" },
    };
    for (const auto &m : map)
        if (t == m.en)
            return QString::fromUtf8(m.zh);
    return t;
}

static QString EggGroupNameZh(const QString &eg)
{
    static const struct { const char *en; const char *zh; } map[] = {
        { "MONSTER", "怪兽" }, { "WATER_1", "水中1" }, { "WATER_2", "水中2" },
        { "WATER_3", "水中3" }, { "WATER1", "水中1" }, { "WATER2", "水中2" },
        { "WATER3", "水中3" }, { "BUG", "虫" }, { "FLYING", "飞行" },
        { "FIELD", "陆上" }, { "FAIRY", "妖精" }, { "GRASS", "植物" },
        { "HUMAN_LIKE", "人型" }, { "HUMANLIKE", "人型" },
        { "DRAGON", "龙" }, { "MINERAL", "矿物" },
        { "AMORPHOUS", "不定形" }, { "DITTO", "百变怪" },
        { "NO_EGGS_DISCOVERED", "未发现蛋群" },
    };
    for (const auto &m : map)
        if (eg == m.en)
            return QString::fromUtf8(m.zh);
    return eg;
}

static QString GrowthName(int g)
{
    static const char *names[] = { "较快 (Medium Fast)", "慢速波动 (Erratic)", "快速波动 (Fluctuating)",
                                   "较慢 (Medium Slow)", "快 (Fast)", "慢 (Slow)" };
    if (g >= 0 && g < 6)
        return QString::fromUtf8(names[g]);
    return QString::number(g);
}

static unsigned int ExpForLevel(int growth, int level)
{
    unsigned int n;
    unsigned int n2;
    unsigned int n3;
    /* All of the game's growth tables store 1 experience at level 1; the
     * closed-form formulas wrap (medium-slow) or return 0 below level 2. */
    if (level <= 1)
        return 1;
    if (level > 100)
        level = 100;
    n = (unsigned int)level;
    n2 = n * n;
    n3 = n2 * n;
    switch (growth)
    {
    case 1:
        if (level <= 50) return (100 - n) * n3 / 50;
        if (level <= 68) return (150 - n) * n3 / 100;
        if (level <= 98) return (((1911 - 10 * n) / 3) * n3) / 500;
        return (160 - n) * n3 / 100;
    case 2:
        if (level <= 15) return (((n + 1) / 3 + 24) * n3) / 50;
        if (level <= 36) return ((n + 14) * n3) / 50;
        return (((n / 2) + 32) * n3) / 50;
    case 3:
        return (6 * n3) / 5 - 15 * n2 + 100 * n - 140;
    case 4:
        return (4 * n3) / 5;
    case 5:
        return (5 * n3) / 4;
    case 0:
    default:
        return n3;
    }
}

static unsigned int FindPersonality(int nature, bool shiny, unsigned int otId)
{
    for (unsigned int h = 0; h < 0x10000; h++)
    {
        unsigned int base = h << 16;
        if (shiny)
        {
            unsigned int shininess = (h ^ (otId >> 16) ^ (otId & 0xFFFF)) & 0xFFFF;
            for (int s = 0; s < 8; s++)
            {
                unsigned int l = shininess ^ (unsigned int)s;
                if (((base | l) % 25) == (unsigned int)nature)
                    return base | l;
            }
        }
        else
        {
            for (unsigned int l = 0; l < 0x10000; l++)
            {
                unsigned int pid = base | l;
                unsigned int sv = ((pid >> 16) ^ (otId >> 16) ^ (pid & 0xFFFF) ^ (otId & 0xFFFF)) & 0xFFFF;
                if ((pid % 25) == (unsigned int)nature && sv >= 8)
                    return pid;
            }
        }
    }
    return 0;
}

static QString tradeSlotFilePath()
{
    /* Keep the live slot file next to the tools directory. The old %TEMP%
     * location was not reliably writable on this machine, which made the
     * bot ignore the in-game "select partner slot" command. */
    return QDir::cleanPath(QDir(QCoreApplication::applicationDirPath())
                               .filePath(QStringLiteral("../trade_bot_slot.txt")));
}

static void writeTradeSlotFile(int slot)
{
    QFile f(tradeSlotFilePath());
    if (f.open(QIODevice::WriteOnly | QIODevice::Truncate))
    {
        f.write(QByteArray::number(slot));
        f.write("\n");
    }
}

static int readTradeSlotFile()
{
    QFile f(tradeSlotFilePath());
    if (!f.open(QIODevice::ReadOnly))
        return -1;
    bool ok = false;
    int v = QString::fromUtf8(f.readAll()).trimmed().toInt(&ok);
    if (!ok || v < 0 || v > 5)
        return -1;
    return v;
}

/* Keep the previous file next to each repository. Drag/drop and the delete
 * cell auto-save immediately, so this gives a one-step undo path for an
 * accidental drop. */
static void BackupFileBeforeWrite(const QString &path)
{
    QFileInfo fi(path);
    if (!fi.exists() || fi.size() == 0)
        return;
    const QString backup = path + QStringLiteral(".bak");
    QFile::remove(backup);
    QFile::copy(path, backup);
}

class MainWindow : public QWidget
{
    Q_OBJECT

public:
    explicit MainWindow(QWidget *parent = nullptr);

protected:
    void closeEvent(QCloseEvent *e) override;

private slots:
    void onSlotChanged(int index);
    void onLoad();
    void onSave();
    void onBrowse();
    void onStart();
    void onStop();
    void onModeChanged(int index);
    void onReadOutput();
    void onBotFinished(int code, QProcess::ExitStatus status);
    void onSpeciesEdited();
    void onDerivedChanged();
    void onRangeChanged(int index);
    void onCellClicked(int range, int index);
    void onCellActivated(int range, int index);
    void onCellDrop(int srcRange, int srcIndex, int dstRange, int dstIndex);
    void onCellContextMenu(int range, int index, const QPoint &globalPos);
    void copySlotToClipboard(int range, int index);
    void pasteClipboardToSlot(int range, int index);
    void onReceivedContextMenu(const QPoint &pos);
    void copyReceivedToClipboard(int idx);
    void onClearSelected();
    void onReceivedRefresh();
    void onReceivedSelectionChanged();
    void onReceivedCopy();

private:
    void readSlot(int index);
    void showSlot(int index);
    MonSlot &slotRef(int index);
    QString storagePath() const;
    QString receivedPath() const;
    QString tradeSwapsPath() const;
    bool loadStorageFile(const QString &path);
    bool saveStorageFile(const QString &path);
    void refreshReceived(bool force);
    bool savePartyFile(const QString &path);
    bool loadPartyFile(const QString &path);
    void appendLog(const QString &text);
    QString findAbove(const QString &name) const;
    void loadDataFiles();
    const SpeciesInfo *findSpeciesById(int id) const;
    const SpeciesInfo *findSpeciesByText(const QString &text) const;
    const MoveInfo *findMoveByText(const QString &text) const;
    const AbilityInfo *findAbilityByIdent(const QString &ident) const;
    const ItemInfo *findItemById(int id) const;
    void buildSpeciesCombo();
    void buildMoveCombos();
    void buildItemCombo();
    void updateSpeciesInfo(bool resetFields);
    void updateDerived();
    void commitEditorSlot();
    void refreshBoxGrid();
    void refreshCell(int range, int index);
    void setSelection(int range, int index, bool flushEditor);
    void finalizeRecvMon(RecvMon &r) const;
    MonSlot slotFromRecvMon(const RecvMon &r) const;
    void processTradeSwaps();
    void loadSpriteRoot();
    QPixmap spriteForIdent(const QString &ident, int size);
    bool migrateStorageDeleteSlot();
    const MonSlot &slotAt(int range, int index) const;
    MonSlot &slotAt(int range, int index);
    bool slotIsFilled(const MonSlot &slot) const;
    QString slotDisplayName(const MonSlot &slot) const;

    MonSlot m_slots[6];
    int m_curSlot = 0;
    int m_curRange = 0; /* 0 = party, 1 = storage */
    QVector<MonSlot> m_storage;
    QVector<RecvMon> m_recvMons;
    MonSlot m_clipboardSlot;
    QString m_clipboardLabel;
    bool m_hasClipboardSlot = false;
    int m_recvSelected = -1;
    QString m_recvSig;
    bool m_loading = false;
    QProcess *m_proc = nullptr;
    QString m_botExe;
    QString m_defaultParty;
    int m_lastSpeciesId = 0;

    std::vector<SpeciesInfo> m_speciesData;
    std::vector<MoveInfo> m_moves;
    std::vector<ItemInfo> m_items;
    std::vector<AbilityInfo> m_abilities;

    // top / launch
    QComboBox *m_mode = nullptr;
    QLineEdit *m_com = nullptr;
    QLabel *m_comLabel = nullptr;
    QLineEdit *m_party = nullptr;
    QComboBox *m_tradeSlot = nullptr;
    QComboBox *m_range = nullptr;
    QComboBox *m_slot = nullptr;
    QCheckBox *m_use = nullptr;
    QPushButton *m_start = nullptr;
    QPushButton *m_stop = nullptr;
    QLabel *m_status = nullptr;

    // pages
    QListWidget *m_tabs = nullptr;
    QStackedWidget *m_pages = nullptr;

    // main page
    QComboBox *m_species = nullptr;
    QLineEdit *m_pid = nullptr;
    QCheckBox *m_shiny = nullptr;
    QLineEdit *m_nick = nullptr;
    QSpinBox *m_level = nullptr;
    QLineEdit *m_exp = nullptr;
    QComboBox *m_nature = nullptr;
    QComboBox *m_ability = nullptr;
    QComboBox *m_item = nullptr;
    QSpinBox *m_friendship = nullptr;
    QLineEdit *m_ot = nullptr;
    QLineEdit *m_otid = nullptr;
    QLabel *m_typeLabel = nullptr;
    QLabel *m_genderLabel = nullptr;
    QLabel *m_baseLabel = nullptr;
    QLabel *m_eggLabel = nullptr;
    QLabel *m_hatchLabel = nullptr;
    QLabel *m_catchLabel = nullptr;
    QLabel *m_growthLabel = nullptr;
    QLabel *m_expYieldLabel = nullptr;
    QLabel *m_baseFriendLabel = nullptr;
    QLabel *m_evYieldLabel = nullptr;

    // stats page
    QSpinBox *m_iv[6] = { nullptr };
    QSpinBox *m_ev[6] = { nullptr };
    QLabel *m_evTotal = nullptr;
    QLabel *m_statValue[6] = { nullptr };

    // moves page
    QComboBox *m_move[4] = { nullptr };
    QLabel *m_moveInfo[4] = { nullptr };

    // OT page
    QComboBox *m_otGender = nullptr;
    QComboBox *m_language = nullptr;
    QComboBox *m_ball = nullptr;

    // party / box panel
    QVector<MonCell *> m_partyCells;
    QVector<MonCell *> m_boxCells;
    QString m_spriteRoot;
    QHash<QString, QPixmap> m_spriteCache;

    // received page
    QListWidget *m_recvList = nullptr;
    QLabel *m_recvPath = nullptr;
    QPlainTextEdit *m_recvDetail = nullptr;
    QTimer *m_recvTimer = nullptr;

    QPlainTextEdit *m_log = nullptr;
};



QString MainWindow::findAbove(const QString &name) const
{
    QString dir = QCoreApplication::applicationDirPath();
    for (int i = 0; i < 4; i++)
    {
        QString p = QDir(dir).filePath(name);
        if (QFile::exists(p))
            return p;
        dir = QDir(dir).absoluteFilePath("..");
    }
    return QDir(QCoreApplication::applicationDirPath()).filePath(name);
}

static QStringList SplitTsv(const QString &line)
{
    return line.split('\t');
}

void MainWindow::loadDataFiles()
{
    // species
    {
        QFile f(findAbove("poke_species.tsv"));
        if (f.open(QIODevice::ReadOnly))
        {
            bool header = true;
            while (!f.atEnd())
            {
                QString line = QString::fromUtf8(f.readLine()).trimmed();
                if (line.isEmpty())
                    continue;
                if (header) { header = false; continue; }
                QStringList c = SplitTsv(line);
                if (c.size() < 28)
                    continue;
                SpeciesInfo s;
                s.id = c[0].toInt();
                s.ident = c[1];
                s.display = c[2];
                s.displayZh = c[3];
                s.growth = c[4].toInt();
                s.type1 = c[5];
                s.type2 = c[6];
                for (int i = 0; i < 6; i++)
                    s.base[i] = c[7 + i].toInt();
                s.ability1 = c[13];
                s.ability2 = c[14];
                s.gender = c[15].toInt();
                s.catchRate = c[16].toInt();
                s.expYield = c[17].toInt();
                s.egg1 = c[18];
                s.egg2 = c[19];
                s.eggCycles = c[20].toInt();
                s.friendship = c[21].toInt();
                for (int i = 0; i < 6; i++)
                    s.ev[i] = c[22 + i].toInt();
                m_speciesData.push_back(s);
            }
            f.close();
        }
    }
    // moves
    {
        QFile f(findAbove("poke_moves.tsv"));
        if (f.open(QIODevice::ReadOnly))
        {
            bool header = true;
            while (!f.atEnd())
            {
                QString line = QString::fromUtf8(f.readLine()).trimmed();
                if (line.isEmpty())
                    continue;
                if (header) { header = false; continue; }
                QStringList c = SplitTsv(line);
                if (c.size() < 8)
                    continue;
                MoveInfo m;
                m.id = c[0].toInt();
                m.ident = c[1];
                m.display = c[2];
                m.displayZh = c[3];
                m.type = c[4];
                m.power = c[5].toInt();
                m.accuracy = c[6].toInt();
                m.pp = c[7].toInt();
                m_moves.push_back(m);
            }
            f.close();
        }
    }
    // items
    {
        QFile f(findAbove("poke_items.tsv"));
        if (f.open(QIODevice::ReadOnly))
        {
            bool header = true;
            while (!f.atEnd())
            {
                QString line = QString::fromUtf8(f.readLine()).trimmed();
                if (line.isEmpty())
                    continue;
                if (header) { header = false; continue; }
                QStringList c = SplitTsv(line);
                if (c.size() < 4)
                    continue;
                ItemInfo it;
                it.id = c[0].toInt();
                it.ident = c[1];
                it.display = c[2];
                it.displayZh = c[3];
                m_items.push_back(it);
            }
            f.close();
        }
    }
    // abilities
    {
        QFile f(findAbove("poke_abilities.tsv"));
        if (f.open(QIODevice::ReadOnly))
        {
            bool header = true;
            while (!f.atEnd())
            {
                QString line = QString::fromUtf8(f.readLine()).trimmed();
                if (line.isEmpty())
                    continue;
                if (header) { header = false; continue; }
                QStringList c = SplitTsv(line);
                if (c.size() < 4)
                    continue;
                AbilityInfo a;
                a.id = c[0].toInt();
                a.ident = c[1];
                a.display = c[2];
                a.displayZh = c[3];
                m_abilities.push_back(a);
            }
            f.close();
        }
    }
}

const SpeciesInfo *MainWindow::findSpeciesById(int id) const
{
    for (const auto &s : m_speciesData)
        if (s.id == id)
            return &s;
    return nullptr;
}

const SpeciesInfo *MainWindow::findSpeciesByText(const QString &text) const
{
    QString t = text.trimmed();
    bool ok = false;
    int n = t.toInt(&ok);
    Q_UNUSED(ok);
    if (n != 0)
        return findSpeciesById(n);
    for (const auto &s : m_speciesData)
    {
        if (s.ident.compare(t, Qt::CaseInsensitive) == 0
         || s.display.compare(t, Qt::CaseInsensitive) == 0
         || (!s.displayZh.isEmpty() && s.displayZh == t))
            return &s;
    }
    return nullptr;
}

const MoveInfo *MainWindow::findMoveByText(const QString &text) const
{
    QString t = text.trimmed();
    if (t.isEmpty())
        return nullptr;
    bool ok = false;
    int n = t.toInt(&ok);
    if (ok)
    {
        for (const auto &m : m_moves)
            if (m.id == n)
                return &m;
        return nullptr;
    }
    for (const auto &m : m_moves)
        if (m.ident.compare(t, Qt::CaseInsensitive) == 0
         || m.display.compare(t, Qt::CaseInsensitive) == 0
         || (!m.displayZh.isEmpty() && m.displayZh == t))
            return &m;
    return nullptr;
}

const AbilityInfo *MainWindow::findAbilityByIdent(const QString &ident) const
{
    for (const auto &a : m_abilities)
        if (a.ident.compare(ident, Qt::CaseInsensitive) == 0)
            return &a;
    return nullptr;
}

const ItemInfo *MainWindow::findItemById(int id) const
{
    for (const auto &it : m_items)
        if (it.id == id)
            return &it;
    return nullptr;
}

void MainWindow::buildSpeciesCombo()
{
    QSignalBlocker block(m_species);
    m_species->clear();
    QStringList names;
    for (const auto &s : m_speciesData)
    {
        QString disp = s.displayZh.isEmpty() ? s.display : s.displayZh;
        m_species->addItem(disp, s.ident);
        names << disp;
        if (s.display != disp)
            names << s.display;
    }
    QCompleter *comp = new QCompleter(names, this);
    comp->setCaseSensitivity(Qt::CaseInsensitive);
    comp->setFilterMode(Qt::MatchContains);
    comp->setCompletionMode(QCompleter::PopupCompletion);
    m_species->setCompleter(comp);
}

void MainWindow::buildMoveCombos()
{
    for (int i = 0; i < 4; i++)
    {
        QStringList names;
        names << "(无)";
        for (const auto &m : m_moves)
        {
            QString disp = m.displayZh.isEmpty() ? m.display : m.displayZh;
            names << disp;
            if (m.display != disp)
                names << m.display;
        }
        QSignalBlocker block(m_move[i]);
        m_move[i]->clear();
        m_move[i]->addItem("(无)", "NONE");
        for (const auto &m : m_moves)
            m_move[i]->addItem(m.displayZh.isEmpty() ? m.display : m.displayZh, m.ident);
        QCompleter *comp = new QCompleter(names, this);
        comp->setCaseSensitivity(Qt::CaseInsensitive);
        comp->setFilterMode(Qt::MatchContains);
        comp->setCompletionMode(QCompleter::PopupCompletion);
        m_move[i]->setCompleter(comp);
    }
}

void MainWindow::buildItemCombo()
{
    QSignalBlocker block(m_item);
    m_item->clear();
    m_item->addItem("(无)", 0);
    for (const auto &it : m_items)
        m_item->addItem(it.displayZh.isEmpty() ? it.display : it.displayZh, it.id);
    QStringList names;
    names << "(无)";
    for (const auto &it : m_items)
    {
        QString disp = it.displayZh.isEmpty() ? it.display : it.displayZh;
        names << disp;
        if (it.display != disp)
            names << it.display;
    }
    QCompleter *comp = new QCompleter(names, this);
    comp->setCaseSensitivity(Qt::CaseInsensitive);
    comp->setFilterMode(Qt::MatchContains);
    comp->setCompletionMode(QCompleter::PopupCompletion);
    m_item->setCompleter(comp);
}

static QString CleanToken(QString s)
{
    s = s.trimmed();
    s.replace(QRegularExpression("\\s+"), "_");
    return s;
}

static void ParseSlotLine(const QString &line, int &slotOut, MonSlot &s)
{
    slotOut = -1;
    for (const QString &tok : line.split(QRegularExpression("\\s+"), Qt::SkipEmptyParts))
    {
        int eq = tok.indexOf('=');
        if (eq <= 0)
            continue;
        QString k = tok.left(eq);
        QString v = tok.mid(eq + 1);
        if (k == "slot")
            slotOut = v.toInt();
        else if (k == "species")
            s.species = v;
        else if (k == "level")
            s.level = v;
        else if (k == "nature")
            s.nature = v;
        else if (k == "shiny")
            s.shiny = (v != "0");
        else if (k == "ivs")
            s.ivs = v;
        else if (k == "evs")
            s.evs = v;
        else if (k == "moves")
            s.moves = v;
        else if (k == "item")
            s.item = v;
        else if (k == "nick")
            s.nick = v;
        else if (k == "ot")
            s.ot = v;
        else if (k == "otid" || k == "ot-id")
            s.otid = v;
        else if (k == "ability")
            s.ability = v.toInt();
        else if (k == "friendship")
            s.friendship = v.toInt();
        else if (k == "language")
            s.language = v.toInt();
        else if (k == "otgender" || k == "ot-gender")
            s.otGender = v.toInt();
        else if (k == "ball")
            s.ball = v.toInt();
    }
}

static QString FormatSlotLine(int index, const MonSlot &s)
{
    return QString("slot=%1 species=%2 level=%3 nature=%4 shiny=%5 ivs=%6 evs=%7 moves=%8 item=%9 nick=%10 ot=%11 otid=%12 ability=%13 friendship=%14 language=%15 otgender=%16 ball=%17\n")
               .arg(index)
               .arg(CleanToken(s.species))
               .arg(CleanToken(s.level))
               .arg(CleanToken(s.nature))
               .arg(s.shiny ? 1 : 0)
               .arg(CleanToken(s.ivs))
               .arg(CleanToken(s.evs))
               .arg(CleanToken(s.moves))
               .arg(CleanToken(s.item))
               .arg(CleanToken(s.nick))
               .arg(CleanToken(s.ot))
               .arg(CleanToken(s.otid))
               .arg(s.ability)
               .arg(s.friendship)
               .arg(s.language)
               .arg(s.otGender)
               .arg(s.ball);
}

bool MainWindow::loadPartyFile(const QString &path)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return false;
    for (int i = 0; i < 6; i++)
        m_slots[i] = DefaultSlot();
    while (!f.atEnd())
    {
        QString line = QString::fromUtf8(f.readLine());
        if (line.startsWith(QChar(0xFEFF)))
            line.remove(0, 1);
        line = line.trimmed();
        if (line.isEmpty() || line.startsWith('#'))
            continue;
        MonSlot s = DefaultSlot();
        int slot = -1;
        ParseSlotLine(line, slot, s);
        if (slot >= 0 && slot < 6)
        {
            s.enabled = true;
            m_slots[slot] = s;
        }
    }
    f.close();
    return true;
}

bool MainWindow::savePartyFile(const QString &path)
{
    readSlot(m_curSlot);
    QString out;
    out += "# trade bot party repository - edited by trade_bot_gui\n";
    out += "# fields: slot species level nature shiny ivs evs moves item nick ot otid ability friendship language otgender ball\n";
    out += "# ivs/evs order: hp,atk,def,speed,spatk,spdef\n";
    for (int i = 0; i < 6; i++)
    {
        const MonSlot &s = m_slots[i];
        if (!s.enabled || s.species.trimmed().isEmpty())
            continue;
        out += FormatSlotLine(i, s);
    }
    BackupFileBeforeWrite(path);
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate))
        return false;
    f.write(out.toUtf8());
    f.close();
    return true;
}

QString MainWindow::storagePath() const
{
    QFileInfo fi(m_party->text().trimmed());
    return QDir(fi.absolutePath()).filePath("bot_storage.txt");
}

QString MainWindow::receivedPath() const
{
    QFileInfo fi(m_party->text().trimmed());
    return QDir(fi.absolutePath()).filePath("bot_received.bin");
}

QString MainWindow::tradeSwapsPath() const
{
    QFileInfo fi(m_party->text().trimmed());
    return QDir(fi.absolutePath()).filePath("bot_trade_swaps.bin");
}

bool MainWindow::loadStorageFile(const QString &path)
{
    if (m_storage.size() != kStorageCap)
        m_storage.resize(kStorageCap);
    for (int i = 0; i < kStorageCap; i++)
        m_storage[i] = EmptySlot();
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return false;
    while (!f.atEnd())
    {
        QString line = QString::fromUtf8(f.readLine());
        if (line.startsWith(QChar(0xFEFF)))
            line.remove(0, 1);
        line = line.trimmed();
        if (line.isEmpty() || line.startsWith('#'))
            continue;
        MonSlot s = EmptySlot();
        int slot = -1;
        ParseSlotLine(line, slot, s);
        if (slot >= 0 && slot < kStorageCap)
        {
            s.enabled = true;
            m_storage[slot] = s;
        }
    }
    f.close();
    migrateStorageDeleteSlot();
    return true;
}

bool MainWindow::saveStorageFile(const QString &path)
{
    readSlot(m_curSlot);
    QString out;
    out += "# trade bot storage repository - edited by trade_bot_gui\n";
    out += "# fields: slot species level nature shiny ivs evs moves item nick ot otid ability friendship language otgender ball\n";
    out += "# ivs/evs order: hp,atk,def,speed,spatk,spdef\n";
    for (int i = 0; i < m_storage.size(); i++)
    {
        const MonSlot &s = m_storage[i];
        if (!s.enabled || s.species.trimmed().isEmpty())
            continue;
        out += FormatSlotLine(i, s);
    }
    BackupFileBeforeWrite(path);
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate))
        return false;
    f.write(out.toUtf8());
    f.close();
    return true;
}

MonSlot &MainWindow::slotRef(int index)
{
    if (m_curRange == 1 && index >= 0 && index < m_storage.size())
        return m_storage[index];
    return m_slots[index];
}

void MainWindow::readSlot(int index)
{
    if (m_curRange == 0 && (index < 0 || index >= 6))
        return;
    if (m_curRange == 1 && (index < 0 || index >= kStorageSlots))
        return;
    MonSlot &s = slotRef(index);
    const SpeciesInfo *sp = findSpeciesByText(m_species->currentText());
    if (sp)
        s.species = sp->ident;
    else
        s.species = CleanToken(m_species->currentText());
    if (m_curRange == 0)
        s.enabled = m_use->isChecked();
    else
        s.enabled = !s.species.isEmpty();
    s.level = QString::number(m_level->value());
    s.nature = m_nature->currentData().isValid() ? m_nature->currentData().toString() : m_nature->currentText();
    s.shiny = m_shiny->isChecked();
    {
        // UI order: HP,Atk,Def,SpA,SpD,Spe ; file order: HP,Atk,Def,Spe,SpA,SpD
        int map[6] = { 0, 1, 2, 4, 5, 3 };
        QStringList ivs, evs;
        for (int i = 0; i < 6; i++)
        {
            ivs << QString::number(m_iv[map[i]]->value());
            evs << QString::number(m_ev[map[i]]->value());
        }
        s.ivs = ivs.join(',');
        s.evs = evs.join(',');
    }
    {
        QStringList mv;
        for (int i = 0; i < 4; i++)
        {
            const MoveInfo *mi = findMoveByText(m_move[i]->currentText());
            if (mi)
                mv << mi->ident;
            else
            {
                QString t = CleanToken(m_move[i]->currentText());
                if (!t.isEmpty() && t != "(无)" && t != "0")
                    mv << t;
            }
        }
        s.moves = mv.join(',');
    }
    {
        const ItemInfo *it = nullptr;
        QString txt = m_item->currentText().trimmed();
        bool ok = false;
        int num = txt.toInt(&ok);
        if (ok)
            it = findItemById(num);
        else
        {
            for (const auto &ii : m_items)
                if (ii.display.compare(txt, Qt::CaseInsensitive) == 0
                 || ii.ident.compare(txt, Qt::CaseInsensitive) == 0
                 || (!ii.displayZh.isEmpty() && ii.displayZh == txt))
                { it = &ii; break; }
        }
        s.item = it ? QString::number(it->id) : (ok ? QString::number(num) : "0");
    }
    s.nick = CleanToken(m_nick->text());
    s.ot = CleanToken(m_ot->text());
    s.otid = CleanToken(m_otid->text());
    s.ability = m_ability->currentIndex() < 0 ? 0 : m_ability->currentData().toInt();
    s.friendship = m_friendship->value();
    s.language = m_language->currentData().toInt();
    s.otGender = m_otGender->currentData().toInt();
    s.ball = m_ball->currentData().toInt();
}

void MainWindow::showSlot(int index)
{
    if (m_curRange == 0 && (index < 0 || index >= 6))
        return;
    if (m_curRange == 1 && (index < 0 || index >= kStorageSlots))
        return;
    const MonSlot &s = slotRef(index);
    m_use->setChecked(s.enabled);
    m_use->setEnabled(m_curRange == 0);
    // species
    {
        const SpeciesInfo *sp = findSpeciesByText(s.species);
        if (sp)
        {
            int idx = m_species->findData(sp->ident);
            if (idx >= 0)
                m_species->setCurrentIndex(idx);
            else
                m_species->setEditText(s.species);
            m_lastSpeciesId = sp->id;
        }
        else
        {
            int idx = m_species->findText(s.species);
            if (idx >= 0)
                m_species->setCurrentIndex(idx);
            else
                m_species->setEditText(s.species);
            m_lastSpeciesId = 0;
        }
    }
    m_nick->setText(s.nick);
    m_level->setValue(s.level.toInt());
    {
        int idx = m_nature->findData(s.nature);
        if (idx < 0)
            idx = m_nature->findText(s.nature);
        if (idx >= 0) m_nature->setCurrentIndex(idx);
    }
    m_shiny->setChecked(s.shiny);
    m_ot->setText(s.ot);
    m_otid->setText(s.otid);
    m_friendship->setValue(s.friendship);
    // language / otgender / ball
    {
        int idx = m_language->findData(s.language);
        if (idx >= 0) m_language->setCurrentIndex(idx);
        idx = m_otGender->findData(s.otGender);
        if (idx >= 0) m_otGender->setCurrentIndex(idx);
        idx = m_ball->findData(s.ball);
        if (idx >= 0) m_ball->setCurrentIndex(idx);
    }
    // item
    {
        int id = s.item.toInt();
        int idx = m_item->findData(id);
        if (idx >= 0) m_item->setCurrentIndex(idx);
        else m_item->setEditText(s.item);
    }
    // ivs / evs (file order -> UI order)
    {
        int map[6] = { 0, 1, 2, 4, 5, 3 }; // UI i -> file index
        QStringList ivs = s.ivs.split(',');
        QStringList evs = s.evs.split(',');
        for (int i = 0; i < 6; i++)
        {
            int f = map[i];
            m_iv[i]->setValue(f < ivs.size() ? ivs[f].toInt() : 0);
            m_ev[i]->setValue(f < evs.size() ? evs[f].toInt() : 0);
        }
    }
    // moves
    {
        QStringList mv = s.moves.split(',', Qt::SkipEmptyParts);
        for (int i = 0; i < 4; i++)
        {
            if (i < mv.size() && !mv[i].trimmed().isEmpty())
            {
                const MoveInfo *mi = findMoveByText(mv[i]);
                int idx = mi ? m_move[i]->findData(mi->ident) : -1;
                if (idx >= 0) m_move[i]->setCurrentIndex(idx);
                else
                {
                    int add = m_move[i]->findText(mv[i]);
                    if (add >= 0) m_move[i]->setCurrentIndex(add);
                    else { m_move[i]->addItem(mv[i], mv[i]); m_move[i]->setCurrentIndex(m_move[i]->count() - 1); }
                }
            }
            else
            {
                m_move[i]->setCurrentIndex(0);
            }
        }
    }
    updateSpeciesInfo(false);
    // ability index after abilities were repopulated
    {
        int idx = m_ability->findData(s.ability);
        if (idx >= 0) m_ability->setCurrentIndex(idx);
    }
    updateDerived();
}

void MainWindow::onSlotChanged(int index)
{
    if (m_loading)
        return;
    setSelection(m_curRange, index, true);
}

void MainWindow::onRangeChanged(int index)
{
    if (m_loading)
        return;
    if (index < 0 || index > 1)
        return;
    setSelection(index, 0, true);
}

bool MainWindow::slotIsFilled(const MonSlot &slot) const
{
    return slot.enabled && !slot.species.trimmed().isEmpty();
}

/* The last cell is a delete target now, so slot 29 is no longer a normal
 * storage position. Keep legacy files lossless: move a Pokemon found there
 * into the first free regular slot, or leave it in place until one frees up. */
bool MainWindow::migrateStorageDeleteSlot()
{
    if (!slotIsFilled(m_storage[kStorageDeleteSlot]))
        return false;
    for (int i = 0; i < kStorageSlots; i++)
    {
        if (!slotIsFilled(m_storage[i]))
        {
            m_storage[i] = m_storage[kStorageDeleteSlot];
            m_storage[i].enabled = true;
            m_storage[kStorageDeleteSlot] = EmptySlot();
            return true;
        }
    }
    return false;
}

const MonSlot &MainWindow::slotAt(int range, int index) const
{
    if (range == 1 && index >= 0 && index < m_storage.size())
        return m_storage[index];
    return m_slots[index];
}

MonSlot &MainWindow::slotAt(int range, int index)
{
    if (range == 1 && index >= 0 && index < m_storage.size())
        return m_storage[index];
    return m_slots[index];
}

QString MainWindow::slotDisplayName(const MonSlot &slot) const
{
    const SpeciesInfo *sp = findSpeciesByText(slot.species);
    if (sp != nullptr)
        return sp->displayZh.isEmpty() ? sp->display : sp->displayZh;
    return slot.species;
}

void MainWindow::finalizeRecvMon(RecvMon &r) const
{
    const SpeciesInfo *sp = findSpeciesById(r.speciesId);
    int growth = sp ? sp->growth : 0;
    int lvl = 1;
    for (int L = 1; L <= 100; L++)
    {
        if ((int)ExpForLevel(growth, L) <= (int)r.exp)
            lvl = L;
    }
    r.level = lvl;
    r.nature = (int)(r.pid % 25);
    const unsigned int sv = ((r.pid >> 16) ^ (r.otId >> 16) ^ (r.pid & 0xFFFF) ^ (r.otId & 0xFFFF)) & 0xFFFF;
    r.shiny = sv < 8;
}

MonSlot MainWindow::slotFromRecvMon(const RecvMon &r) const
{
    const SpeciesInfo *sp = findSpeciesById(r.speciesId);
    MonSlot s = EmptySlot();
    s.enabled = true;
    s.species = sp ? sp->ident : QString::number(r.speciesId);
    s.level = QString::number(r.level);
    s.nature = QString::fromUtf8(sNatures[r.nature % 25]);
    s.shiny = r.shiny;
    {
        static const int map[6] = { 0, 1, 2, 5, 3, 4 }; /* UI order -> bot order (HP,Atk,Def,Spe,SpA,SpD) */
        QStringList ivs, evs;
        for (int i = 0; i < 6; i++)
        {
            ivs << QString::number(r.ivs[map[i]]);
            evs << QString::number(r.evs[map[i]]);
        }
        s.ivs = ivs.join(',');
        s.evs = evs.join(',');
    }
    {
        QStringList mvs;
        for (int i = 0; i < 4; i++)
        {
            if (r.moves[i] == 0)
                continue;
            const MoveInfo *mi = findMoveByText(QString::number(r.moves[i]));
            mvs << (mi ? mi->ident : QString::number(r.moves[i]));
        }
        s.moves = mvs.join(',');
    }
    s.item = QString::number(r.heldItem);
    s.nick = CleanToken(r.nick);
    s.ot = CleanToken(r.otName);
    s.otid = QString("0x%1").arg(r.otId, 8, 16, QChar('0'));
    s.ability = r.abilityNum;
    s.friendship = r.friendship;
    s.language = r.language;
    s.otGender = r.otGender;
    s.ball = r.ball;
    return s;
}

void MainWindow::loadSpriteRoot()
{
    QString root = findAbove("pc_build/graphics/pokemon");
    if (!QDir(root).exists())
        root = findAbove("graphics/pokemon");
    m_spriteRoot = QDir(root).exists() ? root : QString();
}

QPixmap MainWindow::spriteForIdent(const QString &ident, int size)
{
    const QString clean = ident.trimmed();
    if (clean.isEmpty() || m_spriteRoot.isEmpty())
        return QPixmap();

    const QString key = clean.toUpper();
    auto it = m_spriteCache.find(key);
    QPixmap base;
    if (it != m_spriteCache.end())
    {
        base = it.value();
    }
    else
    {
        const QString dir = QDir(m_spriteRoot).filePath(clean.toLower());
        base.load(QDir(dir).filePath("front.png"));
        if (base.isNull())
            base.load(QDir(dir).filePath("icon.png"));
        if (!base.isNull() && base.width() != base.height())
        {
            /* Some front.png files (e.g. Poochyena) contain stacked animation
             * frames. Keeping the full tall image produced a black bar in the
             * party cells; show only the first square frame. */
            const int side = qMin(base.width(), base.height());
            base = base.copy(0, 0, side, side);
        }
        m_spriteCache.insert(key, base);
    }
    if (base.isNull())
        return QPixmap();
    return base.scaled(size, size, Qt::KeepAspectRatio, Qt::FastTransformation);
}

void MainWindow::refreshCell(int range, int index)
{
    MonCell *cell = nullptr;
    if (range == 0 && index >= 0 && index < m_partyCells.size())
        cell = m_partyCells[index];
    else if (range == 1 && index >= 0 && index < m_boxCells.size())
        cell = m_boxCells[index];
    if (cell == nullptr)
        return;

    if (range == 1 && index == kStorageDeleteSlot)
    {
        cell->setDeleteCell();
        return;
    }

    const MonSlot &s = slotAt(range, index);
    cell->setSlot(s, slotDisplayName(s), spriteForIdent(s.species, 44));
    cell->setSelected(m_curRange == range && m_curSlot == index);
}

void MainWindow::refreshBoxGrid()
{
    for (int i = 0; i < 6; i++)
        refreshCell(0, i);
    for (int i = 0; i < kStorageCap; i++)
        refreshCell(1, i);
}

void MainWindow::setSelection(int range, int index, bool flushEditor)
{
    if (m_loading)
        return;
    if (range == 0)
    {
        if (index < 0 || index >= 6)
            return;
    }
    else
    {
        if (range != 1 || index < 0 || index >= kStorageSlots)
            return;
    }

    if (flushEditor)
        readSlot(m_curSlot);

    m_curRange = range;
    m_curSlot = index;
    {
        QSignalBlocker blockRange(m_range);
        QSignalBlocker blockSlot(m_slot);
        m_range->setCurrentIndex(range);
        const int count = (range == 0) ? 6 : kStorageSlots;
        if (m_slot->count() != count)
        {
            m_slot->clear();
            for (int i = 0; i < count; i++)
                m_slot->addItem(QString::number(i));
        }
        m_slot->setCurrentIndex(index);
    }
    m_loading = true;
    showSlot(index);
    m_loading = false;
    refreshBoxGrid();
}

void MainWindow::commitEditorSlot()
{
    if (m_loading)
        return;
    readSlot(m_curSlot);
    refreshCell(m_curRange, m_curSlot);
}

void MainWindow::onCellClicked(int range, int index)
{
    if (range == 1 && index == kStorageDeleteSlot)
        return;
    setSelection(range, index, true);
}

void MainWindow::onCellActivated(int range, int index)
{
    if (range == 1 && index == kStorageDeleteSlot)
        return;
    setSelection(range, index, true);
    m_tabs->setCurrentRow(0);
    m_pages->setCurrentIndex(0);
}

void MainWindow::onCellDrop(int srcRange, int srcIndex, int dstRange, int dstIndex)
{
    if (m_loading)
        return;
    if (srcRange < 0 || srcRange > 1 || dstRange < 0 || dstRange > 1)
        return;

    /* Slot 29 is a drop-to-delete target, never a drag source. */
    if (srcRange == 0)
    {
        if (srcIndex < 0 || srcIndex >= 6)
            return;
    }
    else
    {
        if (srcIndex < 0 || srcIndex >= kStorageSlots)
            return;
    }

    const bool dropOnDelete = (dstRange == 1 && dstIndex == kStorageDeleteSlot);
    if (!dropOnDelete)
    {
        if (dstRange == 0 && (dstIndex < 0 || dstIndex >= 6))
            return;
        if (dstRange == 1 && (dstIndex < 0 || dstIndex >= kStorageSlots))
            return;
        if (srcRange == dstRange && srcIndex == dstIndex)
            return;
    }

    /* Flush whatever is currently in the editor before the arrays move. */
    readSlot(m_curSlot);
    MonSlot &src = slotAt(srcRange, srcIndex);
    if (!slotIsFilled(src))
        return;

    const MonSlot moved = src;
    const bool sourceSelected = (m_curRange == srcRange && m_curSlot == srcIndex);
    const QString partyPath = m_party->text().trimmed().isEmpty() ? m_defaultParty : m_party->text().trimmed();

    if (dropOnDelete)
    {
        src = EmptySlot();
        if (srcRange == 1)
            migrateStorageDeleteSlot();
        if (sourceSelected)
            setSelection(srcRange, srcIndex, false);
        else
            refreshBoxGrid();
        if (srcRange == 0)
            savePartyFile(partyPath);
        else
            saveStorageFile(storagePath());
        refreshBoxGrid();
        appendLog(QString::fromUtf8("删除：%1 %2（%3）")
                      .arg(srcRange == 0 ? QStringLiteral("队伍") : QStringLiteral("仓库"))
                      .arg(srcIndex)
                      .arg(slotDisplayName(moved)));
        return;
    }

    MonSlot &dst = slotAt(dstRange, dstIndex);
    const bool targetFilled = slotIsFilled(dst);
    if (!targetFilled)
    {
        dst = src;
        dst.enabled = true;
        src = EmptySlot();
    }
    else
    {
        MonSlot tmp = dst;
        dst = src;
        src = tmp;
        dst.enabled = true;
        src.enabled = true;
    }
    migrateStorageDeleteSlot();

    /* Do not read the editor back into the source slot here: it still shows
     * the pre-move values. Show the destination instead, then persist. */
    setSelection(dstRange, dstIndex, false);
    if (srcRange == 0 || dstRange == 0)
        savePartyFile(partyPath);
    if (srcRange == 1 || dstRange == 1)
        saveStorageFile(storagePath());
    refreshBoxGrid();

    const QString srcWhere = (srcRange == 0) ? QStringLiteral("队伍") : QStringLiteral("仓库");
    const QString dstWhere = (dstRange == 0) ? QStringLiteral("队伍") : QStringLiteral("仓库");
    appendLog(QString::fromUtf8("%1：%2 %3 → %4 %5（%6）")
                  .arg(targetFilled ? QStringLiteral("交换") : QStringLiteral("移动"))
                  .arg(srcWhere)
                  .arg(srcIndex)
                  .arg(dstWhere)
                  .arg(dstIndex)
                  .arg(slotDisplayName(moved)));
}

void MainWindow::onCellContextMenu(int range, int index, const QPoint &globalPos)
{
    if (m_loading)
        return;
    if (range == 0)
    {
        if (index < 0 || index >= 6)
            return;
    }
    else if (range == 1)
    {
        if (index < 0 || index >= kStorageSlots)
            return;
    }
    else
    {
        return;
    }

    const bool filled = slotIsFilled(slotAt(range, index));
    QMenu menu(this);
    QAction *copyAction = nullptr;
    if (filled)
        copyAction = menu.addAction(QString::fromUtf8("复制"));
    if (filled)
        menu.addSeparator();
    QAction *pasteAction = menu.addAction(QString::fromUtf8("粘贴"));
    pasteAction->setEnabled(m_hasClipboardSlot);

    QAction *chosen = menu.exec(globalPos);
    if (chosen == nullptr)
        return;
    if (chosen == copyAction)
        copySlotToClipboard(range, index);
    else if (chosen == pasteAction)
        pasteClipboardToSlot(range, index);
}

void MainWindow::copySlotToClipboard(int range, int index)
{
    if (m_loading)
        return;
    if (range != 0 && range != 1)
        return;
    if (range == 0 && (index < 0 || index >= 6))
        return;
    if (range == 1 && (index < 0 || index >= kStorageSlots))
        return;

    /* Flush the editor first in case the source slot is the selected slot. */
    readSlot(m_curSlot);
    const MonSlot &s = slotAt(range, index);
    if (!slotIsFilled(s))
        return;

    m_clipboardSlot = s;
    m_clipboardSlot.enabled = true;
    m_clipboardLabel = slotDisplayName(s);
    m_hasClipboardSlot = true;
    appendLog(QString::fromUtf8("已复制：%1 %2（%3）")
                  .arg(range == 0 ? QString::fromUtf8("队伍") : QString::fromUtf8("仓库"))
                  .arg(index)
                  .arg(m_clipboardLabel));
}

void MainWindow::pasteClipboardToSlot(int range, int index)
{
    if (m_loading || !m_hasClipboardSlot)
        return;
    if (range != 0 && range != 1)
        return;
    if (range == 0 && (index < 0 || index >= 6))
        return;
    if (range == 1 && (index < 0 || index >= kStorageSlots))
        return;

    readSlot(m_curSlot);
    const bool targetFilled = slotIsFilled(slotAt(range, index));
    slotAt(range, index) = m_clipboardSlot;
    slotAt(range, index).enabled = true;
    if (range == 1)
        migrateStorageDeleteSlot();

    setSelection(range, index, false);
    const QString partyPath = m_party->text().trimmed().isEmpty() ? m_defaultParty : m_party->text().trimmed();
    if (range == 0)
        savePartyFile(partyPath);
    else
        saveStorageFile(storagePath());
    refreshBoxGrid();

    appendLog(QString::fromUtf8("已粘贴：%1 %2 ← %3%4")
                  .arg(range == 0 ? QString::fromUtf8("队伍") : QString::fromUtf8("仓库"))
                  .arg(index)
                  .arg(m_clipboardLabel)
                  .arg(targetFilled ? QString::fromUtf8("（覆盖原精灵）") : QString()));
}

void MainWindow::onReceivedContextMenu(const QPoint &pos)
{
    QListWidgetItem *it = m_recvList->itemAt(pos);
    if (it == nullptr)
        return;
    m_recvList->setCurrentItem(it);
    const int idx = it->data(Qt::UserRole).toInt();

    QMenu menu(this);
    QAction *copyAction = menu.addAction(QString::fromUtf8("复制"));
    QAction *chosen = menu.exec(m_recvList->viewport()->mapToGlobal(pos));
    if (chosen == copyAction)
        copyReceivedToClipboard(idx);
}

void MainWindow::copyReceivedToClipboard(int idx)
{
    if (idx < 0 || idx >= m_recvMons.size() || !m_recvMons[idx].valid)
        return;
    MonSlot s = slotFromRecvMon(m_recvMons[idx]);
    if (!slotIsFilled(s))
        return;
    s.enabled = true;
    m_clipboardSlot = s;
    m_clipboardLabel = slotDisplayName(s);
    m_hasClipboardSlot = true;
    appendLog(QString::fromUtf8("已复制：收到的精灵 #%1（%2）")
                  .arg(idx)
                  .arg(m_clipboardLabel));
}

void MainWindow::onClearSelected()
{
    if (m_loading)
        return;
    readSlot(m_curSlot);
    const QString name = slotDisplayName(slotAt(m_curRange, m_curSlot));
    if (!slotIsFilled(slotAt(m_curRange, m_curSlot)))
        return;
    slotAt(m_curRange, m_curSlot) = EmptySlot();
    if (m_curRange == 1)
        migrateStorageDeleteSlot();
    setSelection(m_curRange, m_curSlot, false);
    const QString partyPath = m_party->text().trimmed().isEmpty() ? m_defaultParty : m_party->text().trimmed();
    if (m_curRange == 0)
        savePartyFile(partyPath);
    else
        saveStorageFile(storagePath());
    refreshBoxGrid();
    appendLog(QString::fromUtf8("已清空 %1 %2（%3）")
                  .arg(m_curRange == 0 ? QStringLiteral("队伍") : QStringLiteral("仓库"))
                  .arg(m_curSlot)
                  .arg(name));
}

void MainWindow::refreshReceived(bool force)
{
    if (m_recvList == nullptr)
        return;
    QString path = receivedPath();
    QFileInfo fi(path);
    QString sig = fi.exists()
        ? QString("%1:%2").arg(fi.size()).arg(fi.lastModified().toMSecsSinceEpoch())
        : QString("none");
    if (!force && sig == m_recvSig)
        return;
    m_recvSig = sig;
    m_recvMons.clear();
    m_recvSelected = -1;
    bool ok = false;
    if (fi.exists() && fi.size() >= 608)
    {
        QFile f(path);
        if (f.open(QIODevice::ReadOnly))
        {
            QByteArray data = f.readAll();
            f.close();
            if (data.size() >= 608 && memcmp(data.constData(), "RCP1", 4) == 0)
            {
                m_recvSelected = (unsigned char)data[4] | ((unsigned char)data[5] << 8);
                for (int i = 0; i < 6; i++)
                {
                    RecvMon r;
                    DecodeGbaMon((const unsigned char *)data.constData() + 8 + i * 100, i, r);
                    if (r.valid)
                        finalizeRecvMon(r);
                    m_recvMons.push_back(r);
                }
                ok = true;
            }
        }
    }
    {
        QSignalBlocker b(m_recvList);
        m_recvList->clear();
    }
    m_recvPath->setText(QFileInfo(path).fileName());
    m_recvPath->setToolTip(path);
    if (!ok)
    {
        m_recvDetail->setPlainText(QString::fromUtf8("尚无 bot_received.bin。完成一次交易后，bot 会把从游戏存档收到的队伍保存到这里。"));
        return;
    }
    for (int i = 0; i < m_recvMons.size(); i++)
    {
        const RecvMon &r = m_recvMons[i];
        if (!r.valid)
            continue;
        const SpeciesInfo *sp = findSpeciesById(r.speciesId);
        QString name = sp ? (sp->displayZh.isEmpty() ? sp->display : sp->displayZh) : QString::number(r.speciesId);
        QListWidgetItem *it = new QListWidgetItem(QString::fromUtf8("%1%2  %3 Lv.%4%5")
                                                      .arg(i == m_recvSelected ? QString::fromUtf8("★ ") : QString())
                                                      .arg(i)
                                                      .arg(name)
                                                      .arg(r.level)
                                                      .arg(r.shiny ? QString::fromUtf8(" ★") : QString()));
        it->setData(Qt::UserRole, i);
        m_recvList->addItem(it);
    }
    if (m_recvList->count() > 0)
    {
        int row = 0;
        for (int k = 0; k < m_recvList->count(); k++)
        {
            if (m_recvList->item(k)->data(Qt::UserRole).toInt() == m_recvSelected)
            {
                row = k;
                break;
            }
        }
        m_recvList->setCurrentRow(row);
    }
    onReceivedSelectionChanged();
}

void MainWindow::processTradeSwaps()
{
    if (m_loading)
        return;
    QFile f(tradeSwapsPath());
    if (!f.exists() || !f.open(QIODevice::ReadOnly))
        return;
    const QByteArray data = f.readAll();
    f.close();
    const int records = data.size() / kTradeSwapRecordSize;
    if (records <= 0)
        return;

    /* The timer can fire while the editor has unsaved fields; apply those to
     * the arrays first. A swap for the selected party slot then refreshes the
     * editor after the replacement. */
    readSlot(m_curSlot);
    bool applied = false;
    for (int n = 0; n < records; n++)
    {
        const unsigned char *rec = (const unsigned char *)data.constData() + n * kTradeSwapRecordSize;
        if (rec[0] != 'S' || rec[1] != 'W')
            continue;
        const int offeredSlot = rec[2];
        const int receivedSlot = rec[3];
        if (offeredSlot < 0 || offeredSlot >= 6 || receivedSlot < 0 || receivedSlot >= 6)
            continue;
        RecvMon r;
        DecodeGbaMon(rec + 4, receivedSlot, r);
        if (!r.valid)
            continue;
        finalizeRecvMon(r);
        m_slots[offeredSlot] = slotFromRecvMon(r);
        applied = true;
        appendLog(QString::fromUtf8("交易换入：队伍 %1 ← %2（Lv.%3）")
                      .arg(offeredSlot)
                      .arg(slotDisplayName(m_slots[offeredSlot]))
                      .arg(r.level));
    }
    if (!applied)
        return;

    if (m_curRange == 0)
    {
        m_loading = true;
        showSlot(m_curSlot);
        m_loading = false;
    }
    const QString partyPath = m_party->text().trimmed().isEmpty() ? m_defaultParty : m_party->text().trimmed();
    if (!savePartyFile(partyPath))
    {
        appendLog(QString::fromUtf8("交易换入写回失败：%1").arg(partyPath));
        return;
    }

    /* Remove only the bytes we consumed. If the bot appended another trade
     * while this timer was running, keep those newer records. */
    {
        QFile currentFile(tradeSwapsPath());
        if (currentFile.open(QIODevice::ReadOnly))
        {
            const QByteArray current = currentFile.readAll();
            currentFile.close();
            const int processed = records * kTradeSwapRecordSize;
            if (current.size() >= processed && current.left(processed) == data.left(processed))
            {
                QFile out(tradeSwapsPath());
                if (out.open(QIODevice::WriteOnly | QIODevice::Truncate))
                {
                    out.write(current.mid(processed));
                    out.close();
                }
                else
                {
                    appendLog(QString::fromUtf8("交易换入队列清理失败"));
                }
            }
        }
    }
    refreshBoxGrid();
}

void MainWindow::onReceivedRefresh()
{
    refreshReceived(false);
    processTradeSwaps();
    if (m_proc != nullptr)
    {
        int slot = readTradeSlotFile();
        if (slot >= 0 && slot != m_tradeSlot->currentIndex())
        {
            m_tradeSlot->blockSignals(true);
            m_tradeSlot->setCurrentIndex(slot);
            m_tradeSlot->blockSignals(false);
        }
    }
}

void MainWindow::onReceivedSelectionChanged()
{
    QListWidgetItem *it = m_recvList->currentItem();
    if (it == nullptr)
        return;
    int idx = it->data(Qt::UserRole).toInt();
    if (idx < 0 || idx >= m_recvMons.size())
        return;
    const RecvMon &r = m_recvMons[idx];
    if (!r.valid)
        return;
    const SpeciesInfo *sp = findSpeciesById(r.speciesId);
    QString spName = sp ? (sp->displayZh.isEmpty() ? sp->display : sp->displayZh) : QString::number(r.speciesId);
    QString spIdent = sp ? sp->ident : QString::number(r.speciesId);
    QString typeStr = "?";
    if (sp)
    {
        typeStr = TypeNameZh(sp->type1);
        if (sp->type1 != sp->type2)
            typeStr += " / " + TypeNameZh(sp->type2);
    }
    QString abil = "?";
    if (sp)
    {
        QString ident = (r.abilityNum == 0) ? sp->ability1 : sp->ability2;
        if (ident == "NONE")
            abil = QString::fromUtf8("无");
        else
        {
            const AbilityInfo *a = findAbilityByIdent(ident);
            abil = a ? (a->displayZh.isEmpty() ? a->display : a->displayZh) : ident;
        }
    }
    QString item = QString::fromUtf8("无");
    if (r.heldItem != 0)
    {
        const ItemInfo *ii = findItemById(r.heldItem);
        item = ii ? (ii->displayZh.isEmpty() ? ii->display : ii->displayZh) : QString::number(r.heldItem);
    }
    int nat = r.nature % 25;
    QString natName = QString::fromUtf8(sNatureZh[nat]);
    QString natIdent = QString::fromUtf8(sNatures[nat]);
    QStringList lines;
    lines << QString::fromUtf8("宝可梦: %1 (%2)   槽位: %3%4")
                 .arg(spName).arg(spIdent).arg(r.slot)
                 .arg(r.slot == m_recvSelected ? QString::fromUtf8("  ★ 已交换") : QString());
    lines << QString::fromUtf8("属性: %1   等级: %2   性格: %3 (%4)%5")
                 .arg(typeStr).arg(r.level).arg(natName).arg(natIdent)
                 .arg(r.shiny ? QString::fromUtf8("  ★ 闪光") : QString());
    lines << QString::fromUtf8("PID: %1   OT-ID: %2   昵称: %3")
                 .arg(QString("%1").arg(r.pid, 8, 16, QChar('0')).toUpper())
                 .arg(QString("0x%1").arg(r.otId, 8, 16, QChar('0')).toUpper())
                 .arg(r.nick.isEmpty() ? "-" : r.nick);
    lines << QString::fromUtf8("初训家: %1   初训家性别: %2   语言: %3   球种: %4%5")
                 .arg(r.otName.isEmpty() ? "-" : r.otName)
                 .arg(r.otGender ? QString::fromUtf8("♀") : QString::fromUtf8("♂"))
                 .arg(r.language).arg(r.ball)
                 .arg(r.isEgg ? QString::fromUtf8("   (蛋)") : QString());
    lines << QString::fromUtf8("特性: %1   携带物: %2   亲密度: %3   经验: %4")
                 .arg(abil).arg(item).arg(r.friendship).arg(r.exp);
    {
        QStringList mv;
        for (int i = 0; i < 4; i++)
        {
            if (r.moves[i] == 0)
            {
                mv << QString::fromUtf8("(无)");
                continue;
            }
            const MoveInfo *mi = findMoveByText(QString::number(r.moves[i]));
            QString mname = mi ? (mi->displayZh.isEmpty() ? mi->display : mi->displayZh) : QString::number(r.moves[i]);
            mv << QString::fromUtf8("%1 (PP %2)").arg(mname).arg(r.pp[i]);
        }
        lines << QString::fromUtf8("招式: %1").arg(mv.join(" / "));
    }
    lines << QString::fromUtf8("IV: HP %1 攻击 %2 防御 %3 特攻 %4 特防 %5 速度 %6")
                 .arg(r.ivs[0]).arg(r.ivs[1]).arg(r.ivs[2]).arg(r.ivs[3]).arg(r.ivs[4]).arg(r.ivs[5]);
    lines << QString::fromUtf8("EV: HP %1 攻击 %2 防御 %3 特攻 %4 特防 %5 速度 %6")
                 .arg(r.evs[0]).arg(r.evs[1]).arg(r.evs[2]).arg(r.evs[3]).arg(r.evs[4]).arg(r.evs[5]);
    if (sp)
    {
        QStringList sv;
        for (int i = 0; i < 6; i++)
        {
            int base = sp->base[i];
            int iv = r.ivs[i], ev = r.evs[i];
            int val;
            if (i == 0)
                val = ((2 * base + iv + ev / 4) * r.level) / 100 + r.level + 10;
            else
            {
                val = ((2 * base + iv + ev / 4) * r.level) / 100 + 5;
                if (sNatUp[nat] == i)
                    val = val * 110 / 100;
                else if (sNatDown[nat] == i)
                    val = val * 90 / 100;
            }
            sv << QString::fromUtf8("%1 %2").arg(QString::fromUtf8(sCreatureStatNames[i])).arg(val);
        }
        lines << QString::fromUtf8("能力值: %1").arg(sv.join("  "));
    }
    lines << QString::fromUtf8("校验: %1%2")
                 .arg(r.checksumOk ? "OK" : QString::fromUtf8("校验失败"))
                 .arg((r.flags & 0x01) ? QString::fromUtf8("  (坏蛋)") : QString());
    m_recvDetail->setPlainText(lines.join("\n"));
}

void MainWindow::onReceivedCopy()
{
    QListWidgetItem *it = m_recvList->currentItem();
    if (it == nullptr)
    {
        appendLog(QString::fromUtf8("请先选择一个收到的精灵"));
        return;
    }
    int idx = it->data(Qt::UserRole).toInt();
    if (idx < 0 || idx >= m_recvMons.size() || !m_recvMons[idx].valid)
        return;
    const RecvMon &r = m_recvMons[idx];
    int dst = -1;
    for (int i = 0; i < kStorageSlots; i++)
    {
        if (!slotIsFilled(m_storage[i]))
        {
            dst = i;
            break;
        }
    }
    if (dst < 0)
    {
        appendLog(QString::fromUtf8("仓库已满（%1 格）").arg(kStorageSlots));
        return;
    }
    MonSlot s = slotFromRecvMon(r);
    m_storage[dst] = s;
    saveStorageFile(storagePath());
    refreshBoxGrid();
    appendLog(QString::fromUtf8("收到的精灵已存入仓库 %1 (%2)").arg(dst).arg(s.species));
}

void MainWindow::onLoad()
{
    QString path = m_party->text().trimmed();
    if (path.isEmpty())
        path = m_defaultParty;
    m_party->setText(path);
    m_loading = true;
    loadPartyFile(path);
    loadStorageFile(storagePath());
    m_curSlot = 0;
    m_curRange = 0;
    m_recvSig.clear();
    {
        QSignalBlocker b(m_range);
        m_range->setCurrentIndex(0);
    }
    {
        QSignalBlocker b(m_slot);
        m_slot->clear();
        for (int i = 0; i < 6; i++)
            m_slot->addItem(QString::number(i));
        m_slot->setCurrentIndex(0);
    }
    m_use->setEnabled(true);
    showSlot(0);
    m_loading = false;
    refreshBoxGrid();
    refreshReceived(true);
    appendLog(QString::fromUtf8("loaded party: %1").arg(path));
    appendLog(QString::fromUtf8("loaded storage: %1").arg(storagePath()));
    if (slotIsFilled(m_storage[kStorageDeleteSlot]))
        appendLog(QString::fromUtf8("仓库普通格已满：原先在最后一格的精灵暂时保留，腾出一个空位后会自动迁移"));
}

void MainWindow::onSave()
{
    QString path = m_party->text().trimmed();
    if (path.isEmpty())
        path = m_defaultParty;
    m_party->setText(path);
    if (savePartyFile(path))
        appendLog(QString::fromUtf8("saved party: %1").arg(path));
    else
        appendLog(QString::fromUtf8("save failed: %1").arg(path));
    if (saveStorageFile(storagePath()))
        appendLog(QString::fromUtf8("saved storage: %1").arg(storagePath()));
    else
        appendLog(QString::fromUtf8("storage save failed: %1").arg(storagePath()));
}

void MainWindow::onBrowse()
{
    QString path = QFileDialog::getOpenFileName(this, "Party repository", m_party->text(),
                                                "Party files (*.txt);;All files (*.*)");
    if (!path.isEmpty())
    {
        m_party->setText(path);
        onLoad();
    }
}

void MainWindow::appendLog(const QString &text)
{
    m_log->appendPlainText(text);
    m_log->verticalScrollBar()->setValue(m_log->verticalScrollBar()->maximum());
}

void MainWindow::onReadOutput()
{
    if (m_proc == nullptr)
        return;
    QString s = QString::fromUtf8(m_proc->readAllStandardOutput());
    if (!s.isEmpty())
    {
        s.replace("\r\n", "\n");
        if (s.endsWith('\n'))
            s.chop(1);
        appendLog(s);
    }
}

void MainWindow::onBotFinished(int code, QProcess::ExitStatus status)
{
    Q_UNUSED(status);
    appendLog(QString("bot exited, code=%1").arg(code));
    m_start->setEnabled(true);
    m_stop->setEnabled(false);
    m_status->setText("stopped");
    m_proc->deleteLater();
    m_proc = nullptr;
}

void MainWindow::onStart()
{
    if (m_proc != nullptr)
        return;
    QString bot = m_botExe;
    if (!QFile::exists(bot))
    {
        QMessageBox::warning(this, "Trade Bot", QString("trade_bot.exe not found:\n%1").arg(bot));
        return;
    }
    QString path = m_party->text().trimmed();
    if (path.isEmpty())
        path = m_defaultParty;
    m_party->setText(path);
    if (!savePartyFile(path))
        appendLog(QString("save failed: %1").arg(path));
    saveStorageFile(storagePath());
    refreshBoxGrid();

    QStringList args;
    int mode = m_mode->currentIndex();
    if (mode == 1)
        args << "--connect";
    else
        args << "--listen";
    writeTradeSlotFile(m_tradeSlot->currentIndex());
    args << "--party" << path << "--slot" << QString::number(m_tradeSlot->currentIndex());
    args << "--slot-file" << tradeSlotFilePath();

    m_proc = new QProcess(this);
    m_proc->setProcessChannelMode(QProcess::MergedChannels);
    m_proc->setWorkingDirectory(QFileInfo(bot).absolutePath());
    if (mode == 2)
    {
        QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
        env.insert("POKE_LINK_COM", m_com->text().trimmed());
        m_proc->setProcessEnvironment(env);
    }
    connect(m_proc, &QProcess::readyReadStandardOutput, this, &MainWindow::onReadOutput);
    connect(m_proc, &QProcess::finished, this, &MainWindow::onBotFinished);
    appendLog(QString("start: %1 %2").arg(bot, args.join(' ')));
    m_proc->start(bot, args);
    m_start->setEnabled(false);
    m_stop->setEnabled(true);
    m_status->setText("running");
}

void MainWindow::onStop()
{
    if (m_proc != nullptr)
    {
        m_proc->kill();
        m_proc->waitForFinished(500);
    }
}

void MainWindow::onModeChanged(int index)
{
    m_com->setEnabled(index == 2);
    m_comLabel->setEnabled(index == 2);
}

void MainWindow::closeEvent(QCloseEvent *e)
{
    if (m_proc != nullptr)
    {
        m_proc->kill();
        m_proc->waitForFinished(500);
    }
    e->accept();
}

void MainWindow::updateSpeciesInfo(bool resetFields)
{
    const SpeciesInfo *sp = findSpeciesByText(m_species->currentText());
    int oldId = m_lastSpeciesId;
    const SpeciesInfo *oldSp = findSpeciesById(oldId);
    QString oldDisplay = oldSp ? oldSp->display : QString();

    int keepAbility = m_ability->currentData().isValid() ? m_ability->currentData().toInt() : 0;

    if (sp == nullptr)
    {
        m_typeLabel->setText("?");
        m_genderLabel->setText("?");
        m_baseLabel->setText("?");
        m_eggLabel->setText("?");
        m_hatchLabel->setText("?");
        m_catchLabel->setText("?");
        m_growthLabel->setText("?");
        m_expYieldLabel->setText("?");
        m_baseFriendLabel->setText("?");
        m_evYieldLabel->setText("?");
        m_lastSpeciesId = 0;
        return;
    }

    if (resetFields && (m_nick->text().trimmed().isEmpty() || m_nick->text().trimmed() == oldDisplay))
        m_nick->setText(sp->display);
    if (resetFields && oldSp && m_friendship->value() == oldSp->friendship)
        m_friendship->setValue(sp->friendship);

    m_lastSpeciesId = sp->id;

    QString t1 = TypeNameZh(sp->type1);
    QString t2 = TypeNameZh(sp->type2);
    m_typeLabel->setText(QString::fromUtf8("属性: ") + (sp->type1 == sp->type2 ? t1 : (t1 + " / " + t2)));

    if (sp->gender == 255)
        m_genderLabel->setText("无性别");
    else
    {
        double female = sp->gender * 100.0 / 255.0;
        double male = 100.0 - female;
        m_genderLabel->setText(QString::fromUtf8("♂ %1% / ♀ %2%")
                                   .arg(male, 0, 'f', 1)
                                   .arg(female, 0, 'f', 1));
    }
    {
        QStringList parts;
        for (int i = 0; i < 6; i++)
            parts << QString::fromUtf8("%1 %2").arg(sCreatureStatNames[i]).arg(sp->base[i]);
        m_baseLabel->setText(parts.join("    "));
    }
    m_eggLabel->setText(sp->egg1 == sp->egg2 ? EggGroupNameZh(sp->egg1)
                                             : (EggGroupNameZh(sp->egg1) + " / " + EggGroupNameZh(sp->egg2)));
    m_hatchLabel->setText(QString("%1 周期").arg(sp->eggCycles));
    m_catchLabel->setText(QString::number(sp->catchRate));
    m_growthLabel->setText(GrowthName(sp->growth));
    m_expYieldLabel->setText(QString::number(sp->expYield));
    m_baseFriendLabel->setText(QString::number(sp->friendship));
    {
        QStringList parts;
        for (int i = 0; i < 6; i++)
            parts << QString::fromUtf8("%1 +%2").arg(sCreatureStatNames[i]).arg(sp->ev[i]);
        m_evYieldLabel->setText(parts.join("    "));
    }

    // abilities
    {
        QSignalBlocker block(m_ability);
        m_ability->clear();
        auto addAbility = [&](const QString &ident, int data) {
            const AbilityInfo *a = findAbilityByIdent(ident);
            QString disp = a ? (a->displayZh.isEmpty() ? a->display : a->displayZh) : ident;
            if (disp == "NONE" || disp == "-------" || disp == "无")
                disp = "无";
            m_ability->addItem(disp, data);
        };
        addAbility(sp->ability1, 0);
        if (sp->ability2 != "NONE" && sp->ability2 != sp->ability1)
            addAbility(sp->ability2, 1);
        int idx = m_ability->findData(keepAbility);
        m_ability->setCurrentIndex(idx >= 0 ? idx : 0);
    }
}

void MainWindow::onSpeciesEdited()
{
    if (m_loading)
        return;
    const SpeciesInfo *sp = findSpeciesByText(m_species->currentText());
    int newId = sp ? sp->id : 0;
    if (newId != m_lastSpeciesId)
    {
        updateSpeciesInfo(true);
        updateDerived();
    }
    commitEditorSlot();
}

void MainWindow::updateDerived()
{
    const SpeciesInfo *sp = findSpeciesByText(m_species->currentText());
    int level = m_level->value();
    int nature = m_nature->currentIndex();
    int growth = sp ? sp->growth : 0;
    m_exp->setText(QString::number(ExpForLevel(growth, level)));

    unsigned int otId = (unsigned int)m_otid->text().trimmed().toUInt(nullptr, 0);
    unsigned int pid = FindPersonality(nature, m_shiny->isChecked(), otId);
    m_pid->setText(QString("%1").arg(pid, 8, 16, QChar('0')).toUpper());

    int evTotal = 0;
    for (int i = 0; i < 6; i++)
        evTotal += m_ev[i]->value();
    m_evTotal->setText(QString ("%1 / 510").arg(evTotal));
    m_evTotal->setStyleSheet(evTotal > 510 ? "color:#c00000;font-weight:bold;" : "");

    // stat preview
    for (int i = 0; i < 6; i++)
    {
        int base = sp ? sp->base[i] : 0;
        int iv = m_iv[i]->value();
        int ev = m_ev[i]->value();
        int val;
        if (i == 0)
            val = ((2 * base + iv + ev / 4) * level) / 100 + level + 10;
        else
        {
            val = ((2 * base + iv + ev / 4) * level) / 100 + 5;
            if (nature >= 0 && nature < 25)
            {
                if (sNatUp[nature] == i)
                    val = val * 110 / 100;
                else if (sNatDown[nature] == i)
                    val = val * 90 / 100;
            }
        }
        QString mark;
        QString color;
        if (i != 0 && nature >= 0 && nature < 25)
        {
            if (sNatUp[nature] == i)
            {
                mark = QString::fromUtf8(" ↑");
                color = "color:#0a7a0a;font-weight:bold;";
            }
            else if (sNatDown[nature] == i)
            {
                mark = QString::fromUtf8(" ↓");
                color = "color:#b00000;font-weight:bold;";
            }
        }
        m_statValue[i]->setText(QString::number(val) + mark);
        m_statValue[i]->setStyleSheet(color);
    }

    // move info labels
    for (int i = 0; i < 4; i++)
    {
        const MoveInfo *mi = findMoveByText(m_move[i]->currentText());
        if (mi && mi->id != 0)
        {
            m_moveInfo[i]->setText(QString::fromUtf8("属性 %1   威力 %2   命中 %3   PP %4")
                                       .arg(TypeNameZh(mi->type))
                                       .arg(mi->power)
                                       .arg(mi->accuracy)
                                       .arg(mi->pp));
        }
        else
        {
            m_moveInfo[i]->setText("属性 —   威力 —   命中 —   PP —");
        }
    }
}

MainWindow::MainWindow(QWidget *parent) : QWidget(parent)
{
    setWindowTitle("Trade Bot - 宝可梦盒子 (Gen 3)");
    resize(1342, 820);

    m_botExe = findAbove("trade_bot.exe");
    m_defaultParty = findAbove("bot_party.txt");
    {
        QStringList argv = QCoreApplication::arguments();
        int pi = argv.indexOf("--party");
        if (pi >= 0 && pi + 1 < argv.size())
            m_defaultParty = argv[pi + 1];
    }
    loadDataFiles();
    loadSpriteRoot();

    QVBoxLayout *root = new QVBoxLayout(this);
    root->setContentsMargins(8, 8, 8, 8);
    root->setSpacing(6);

    // ---------- top panel ----------
    QWidget *topPanel = new QWidget(this);
    QVBoxLayout *topLay = new QVBoxLayout(topPanel);
    topLay->setContentsMargins(0, 0, 0, 0);
    topLay->setSpacing(4);

    {
        QHBoxLayout *row = new QHBoxLayout();
        row->addWidget(new QLabel("模式", this));
        m_mode = new QComboBox(this);
        m_mode->addItems(QStringList() << "Listen（等待游戏）" << "Connect（主动连接）" << "COM（USB-TTL）");
        row->addWidget(m_mode);
        m_comLabel = new QLabel("COM", this);
        row->addWidget(m_comLabel);
        m_com = new QLineEdit("", this);
        m_com->setMaximumWidth(70);
        row->addWidget(m_com);
        m_start = new QPushButton("启动 bot", this);
        m_stop = new QPushButton("停止", this);
        m_stop->setEnabled(false);
        row->addWidget(m_start);
        row->addWidget(m_stop);
        m_status = new QLabel("idle", this);
        row->addWidget(m_status);
        row->addStretch(1);
        topLay->addLayout(row);
    }
    {
        QHBoxLayout *row = new QHBoxLayout();
        row->addWidget(new QLabel("队伍文件", this));
        m_party = new QLineEdit(this);
        row->addWidget(m_party, 1);
        QPushButton *browse = new QPushButton("...", this);
        QPushButton *load = new QPushButton("加载", this);
        QPushButton *save = new QPushButton("保存", this);
        row->addWidget(browse);
        row->addWidget(load);
        row->addWidget(save);
        row->addSpacing(12);
        row->addWidget(new QLabel("交易槽位（bot 送出）", this));
        m_tradeSlot = new QComboBox(this);
        for (int i = 0; i < 6; i++)
            m_tradeSlot->addItem(QString::number(i));
        m_tradeSlot->setToolTip(QString::fromUtf8("选择 bot 在交换中给出的精灵。bot 运行期间更改也会在下一次选择交换时生效。"));
        row->addWidget(m_tradeSlot);
        topLay->addLayout(row);
        connect(m_tradeSlot, qOverload<int>(&QComboBox::currentIndexChanged), this,
                [](int idx) { writeTradeSlotFile(idx); });
        connect(browse, &QPushButton::clicked, this, &MainWindow::onBrowse);
        connect(load, &QPushButton::clicked, this, &MainWindow::onLoad);
        connect(save, &QPushButton::clicked, this, &MainWindow::onSave);
    }
    {
        QHBoxLayout *row = new QHBoxLayout();
        row->addWidget(new QLabel("范围", this));
        m_range = new QComboBox(this);
        m_range->addItems(QStringList() << "队伍" << "仓库");
        row->addWidget(m_range);
        row->addWidget(new QLabel("槽位", this));
        m_slot = new QComboBox(this);
        for (int i = 0; i < 6; i++)
            m_slot->addItem(QString::number(i));
        row->addWidget(m_slot);
        m_use = new QCheckBox("使用此槽位", this);
        row->addWidget(m_use);
        row->addStretch(1);
        topLay->addLayout(row);
    }
    root->addWidget(topPanel);

    // ---------- middle: left editor tabs + persistent party/box panel ----------
    QHBoxLayout *mid = new QHBoxLayout();
    m_tabs = new QListWidget(this);
    m_tabs->addItems(QStringList() << "主界面" << "数值" << "招式" << "初训家" << "收到的精灵");
    m_tabs->setFixedWidth(104);
    m_tabs->setStyleSheet("QListWidget::item { padding: 10px; }");
    m_pages = new QStackedWidget(this);
    m_pages->setFrameShape(QFrame::StyledPanel);
    mid->addWidget(m_tabs);
    mid->addWidget(m_pages, 1);

    QWidget *boxPanel = new QWidget(this);
    boxPanel->setObjectName("boxPanel");
    boxPanel->setFixedWidth(544);
    boxPanel->setStyleSheet("QWidget#boxPanel { background:#eef0f3; border-left:1px solid #d0d3d8; }");
    QVBoxLayout *boxLay = new QVBoxLayout(boxPanel);
    boxLay->setContentsMargins(8, 8, 8, 8);
    boxLay->setSpacing(4);

    QLabel *boxHint = new QLabel(QString::fromUtf8("拖动格子移动/交换；拖到右下“删除”格删除；单击选中后在左侧编辑，双击打开主界面。"), boxPanel);
    boxHint->setWordWrap(true);
    boxHint->setStyleSheet("color:#4a4f57;");
    boxLay->addWidget(boxHint);

    QLabel *partyTitle = new QLabel(QString::fromUtf8("队伍（6 格）"), boxPanel);
    partyTitle->setStyleSheet("font-weight:bold; color:#202124;");
    boxLay->addWidget(partyTitle);

    QHBoxLayout *partyRow = new QHBoxLayout();
    partyRow->setSpacing(5);
    for (int i = 0; i < 6; i++)
    {
        MonCell *cell = new MonCell(0, i, boxPanel);
        cell->setClickHandler([this](int range, int index) { onCellClicked(range, index); });
        cell->setActivateHandler([this](int range, int index) { onCellActivated(range, index); });
        cell->setDropHandler([this](int sr, int si, int dr, int di) { onCellDrop(sr, si, dr, di); });
        cell->setContextHandler([this](int range, int index, const QPoint &pos) {
            onCellContextMenu(range, index, pos);
        });
        m_partyCells.append(cell);
        partyRow->addWidget(cell);
    }
    boxLay->addLayout(partyRow);

    QLabel *storageTitle = new QLabel(QString::fromUtf8("仓库（5 行 × 6 列，最后格拖入删除）"), boxPanel);
    storageTitle->setStyleSheet("font-weight:bold; color:#202124;");
    boxLay->addWidget(storageTitle);

    QGridLayout *boxGrid = new QGridLayout();
    boxGrid->setSpacing(5);
    for (int i = 0; i < kStorageCap; i++)
    {
        MonCell *cell = new MonCell(1, i, boxPanel);
        cell->setClickHandler([this](int range, int index) { onCellClicked(range, index); });
        cell->setActivateHandler([this](int range, int index) { onCellActivated(range, index); });
        cell->setDropHandler([this](int sr, int si, int dr, int di) { onCellDrop(sr, si, dr, di); });
        cell->setContextHandler([this](int range, int index, const QPoint &pos) {
            onCellContextMenu(range, index, pos);
        });
        m_boxCells.append(cell);
        boxGrid->addWidget(cell, i / 6, i % 6);
    }
    boxLay->addLayout(boxGrid);

    QHBoxLayout *boxFoot = new QHBoxLayout();
    QPushButton *clearSelected = new QPushButton(QString::fromUtf8("清空所选"), boxPanel);
    clearSelected->setToolTip(QString::fromUtf8("把当前选中的队伍/仓库格子清空"));
    boxFoot->addWidget(clearSelected);
    boxFoot->addStretch(1);
    boxLay->addLayout(boxFoot);
    boxLay->addStretch(1);
    connect(clearSelected, &QPushButton::clicked, this, &MainWindow::onClearSelected);

    mid->addWidget(boxPanel, 0);
    root->addLayout(mid, 1);

    // ===== page 0: main =====
    {
        QWidget *page = new QWidget(this);
        QGridLayout *g = new QGridLayout(page);
        g->setContentsMargins(12, 12, 12, 12);
        g->setHorizontalSpacing(10);
        g->setVerticalSpacing(8);

        g->addWidget(new QLabel("种类", page), 0, 0);
        m_species = new QComboBox(page);
        m_species->setEditable(true);
        m_species->setInsertPolicy(QComboBox::NoInsert);
        g->addWidget(m_species, 0, 1, 1, 3);
        m_typeLabel = new QLabel(page);
        g->addWidget(m_typeLabel, 0, 4, 1, 2);

        g->addWidget(new QLabel("PID", page), 1, 0);
        m_pid = new QLineEdit(page);
        m_pid->setReadOnly(true);
        m_pid->setMaximumWidth(110);
        m_pid->setToolTip("由性格/闪光/初训家 ID 自动生成");
        g->addWidget(m_pid, 1, 1);
        m_shiny = new QCheckBox("闪光", page);
        g->addWidget(m_shiny, 1, 2);

        g->addWidget(new QLabel("昵称", page), 2, 0);
        m_nick = new QLineEdit(page);
        g->addWidget(m_nick, 2, 1, 1, 3);

        g->addWidget(new QLabel("等级", page), 3, 0);
        m_level = new QSpinBox(page);
        m_level->setRange(1, 100);
        m_level->setValue(50);
        g->addWidget(m_level, 3, 1);
        g->addWidget(new QLabel("经验值", page), 3, 2);
        m_exp = new QLineEdit(page);
        m_exp->setReadOnly(true);
        g->addWidget(m_exp, 3, 3);

        g->addWidget(new QLabel("性格", page), 4, 0);
        m_nature = new QComboBox(page);
        for (int i = 0; i < 25; i++)
            m_nature->addItem(NatureDisplay(i), QString::fromUtf8(sNatures[i]));
        m_nature->setMinimumWidth(260);
        g->addWidget(m_nature, 4, 1);
        g->addWidget(new QLabel("特性", page), 4, 2);
        m_ability = new QComboBox(page);
        g->addWidget(m_ability, 4, 3);

        g->addWidget(new QLabel("携带物", page), 5, 0);
        m_item = new QComboBox(page);
        m_item->setEditable(true);
        m_item->setInsertPolicy(QComboBox::NoInsert);
        g->addWidget(m_item, 5, 1, 1, 3);
        g->addWidget(new QLabel("亲密度", page), 5, 4);
        m_friendship = new QSpinBox(page);
        m_friendship->setRange(0, 255);
        m_friendship->setValue(70);
        g->addWidget(m_friendship, 5, 5);

        g->addWidget(new QLabel("初训家", page), 6, 0);
        QLabel *otHint = new QLabel("在“初训家”页编辑", page);
        otHint->setStyleSheet("color:#808080;");
        g->addWidget(otHint, 6, 1, 1, 3);

        QFrame *line = new QFrame(page);
        line->setFrameShape(QFrame::HLine);
        line->setFrameShadow(QFrame::Sunken);
        g->addWidget(line, 7, 0, 1, 6);

        g->addWidget(new QLabel("性别比例", page), 8, 0);
        m_genderLabel = new QLabel(page);
        g->addWidget(m_genderLabel, 8, 1, 1, 4);

        g->addWidget(new QLabel("种族值", page), 9, 0);
        m_baseLabel = new QLabel(page);
        g->addWidget(m_baseLabel, 9, 1, 1, 5);

        g->addWidget(new QLabel("努力值奖励", page), 10, 0);
        m_evYieldLabel = new QLabel(page);
        g->addWidget(m_evYieldLabel, 10, 1, 1, 5);

        g->addWidget(new QLabel("蛋群", page), 11, 0);
        m_eggLabel = new QLabel(page);
        g->addWidget(m_eggLabel, 11, 1);
        g->addWidget(new QLabel("孵化周期", page), 11, 2);
        m_hatchLabel = new QLabel(page);
        g->addWidget(m_hatchLabel, 11, 3);
        g->addWidget(new QLabel("捕获率", page), 11, 4);
        m_catchLabel = new QLabel(page);
        g->addWidget(m_catchLabel, 11, 5);

        g->addWidget(new QLabel("经验类型", page), 12, 0);
        m_growthLabel = new QLabel(page);
        g->addWidget(m_growthLabel, 12, 1, 1, 2);
        g->addWidget(new QLabel("基础经验", page), 12, 3);
        m_expYieldLabel = new QLabel(page);
        g->addWidget(m_expYieldLabel, 12, 4);
        g->addWidget(new QLabel("基础亲密度", page), 13, 0);
        m_baseFriendLabel = new QLabel(page);
        g->addWidget(m_baseFriendLabel, 13, 1, 1, 2);

        g->setColumnStretch(1, 1);
        g->setColumnStretch(3, 1);
        g->setRowStretch(14, 1);
        m_pages->addWidget(page);
    }

    // ===== page 1: stats =====
    {
        QWidget *page = new QWidget(this);
        QGridLayout *g = new QGridLayout(page);
        g->setContentsMargins(12, 12, 12, 12);
        g->setHorizontalSpacing(10);
        g->setVerticalSpacing(8);

        g->addWidget(new QLabel("个体值 (0-31)", page), 0, 0, 1, 7);
        for (int i = 0; i < 6; i++)
        {
            g->addWidget(new QLabel(sCreatureStatNames[i], page), 1, i + 1);
            m_iv[i] = new QSpinBox(page);
            m_iv[i]->setRange(0, 31);
            m_iv[i]->setValue(31);
            g->addWidget(m_iv[i], 2, i + 1);
        }
        g->addWidget(new QLabel("努力值 (0-255)", page), 3, 0, 1, 7);
        for (int i = 0; i < 6; i++)
        {
            g->addWidget(new QLabel(sCreatureStatNames[i], page), 4, i + 1);
            m_ev[i] = new QSpinBox(page);
            m_ev[i]->setRange(0, 255);
            m_ev[i]->setValue(i == 0 || i == 1 ? 252 : (i == 5 ? 4 : 0));
            g->addWidget(m_ev[i], 5, i + 1);
        }
        g->addWidget(new QLabel("合计", page), 6, 0);
        m_evTotal = new QLabel(page);
        g->addWidget(m_evTotal, 6, 1, 1, 2);

        QFrame *line = new QFrame(page);
        line->setFrameShape(QFrame::HLine);
        g->addWidget(line, 7, 0, 1, 7);

        g->addWidget(new QLabel("能力值预览（当前等级）", page), 8, 0, 1, 7);
        for (int i = 0; i < 6; i++)
        {
            g->addWidget(new QLabel(sCreatureStatNames[i], page), 9, i + 1);
            m_statValue[i] = new QLabel("0", page);
            g->addWidget(m_statValue[i], 10, i + 1);
        }
        g->setRowStretch(11, 1);
        m_pages->addWidget(page);
    }

    // ===== page 2: moves =====
    {
        QWidget *page = new QWidget(this);
        QGridLayout *g = new QGridLayout(page);
        g->setContentsMargins(12, 12, 12, 12);
        g->setHorizontalSpacing(10);
        g->setVerticalSpacing(10);
        for (int i = 0; i < 4; i++)
        {
            g->addWidget(new QLabel(QString("招式 %1").arg(i + 1), page), i, 0);
            m_move[i] = new QComboBox(page);
            m_move[i]->setEditable(true);
            m_move[i]->setInsertPolicy(QComboBox::NoInsert);
            g->addWidget(m_move[i], i, 1);
            m_moveInfo[i] = new QLabel(page);
            g->addWidget(m_moveInfo[i], i, 2);
        }
        g->setColumnStretch(1, 1);
        g->setRowStretch(4, 1);
        m_pages->addWidget(page);
    }

    // ===== page 3: OT =====
    {
        QWidget *page = new QWidget(this);
        QGridLayout *g = new QGridLayout(page);
        g->setContentsMargins(12, 12, 12, 12);
        g->setHorizontalSpacing(10);
        g->setVerticalSpacing(10);

        g->addWidget(new QLabel("初训家名字", page), 0, 0);
        g->addWidget(m_ot = new QLineEdit(page), 0, 1);
        g->addWidget(new QLabel("初训家 ID", page), 0, 2);
        g->addWidget(m_otid = new QLineEdit(page), 0, 3);

        g->addWidget(new QLabel("初训家性别", page), 1, 0);
        m_otGender = new QComboBox(page);
        m_otGender->addItem("♂ 男", 0);
        m_otGender->addItem("♀ 女", 1);
        g->addWidget(m_otGender, 1, 1);

        g->addWidget(new QLabel("语言", page), 2, 0);
        m_language = new QComboBox(page);
        m_language->addItem("JPN 日语", 1);
        m_language->addItem("ENG 英语", 2);
        m_language->addItem("FRA 法语", 3);
        m_language->addItem("ITA 意大利语", 4);
        m_language->addItem("GER 德语", 5);
        m_language->addItem("SPA 西班牙语", 7);
        g->addWidget(m_language, 2, 1);

        g->addWidget(new QLabel("球种", page), 3, 0);
        m_ball = new QComboBox(page);
        m_ball->addItem("大师球", 1);
        m_ball->addItem("高级球", 2);
        m_ball->addItem("超级球", 3);
        m_ball->addItem("精灵球", 4);
        m_ball->addItem("狩猎球", 5);
        m_ball->addItem("捕网球", 6);
        m_ball->addItem("潜水球", 7);
        m_ball->addItem("巢穴球", 8);
        m_ball->addItem("重复球", 9);
        m_ball->addItem("计时球", 10);
        m_ball->addItem("豪华球", 11);
        m_ball->addItem("先机球", 12);
        m_ball->setCurrentIndex(3);
        g->addWidget(m_ball, 3, 1);

        QLabel *note = new QLabel(QString::fromUtf8("注：Gen 3 没有薄荷/形态选择；性格与 PID 联动，"
                                                    "特性槽位由 PID 决定，这里的手动选择会写入 abilityNum。"
                                                    "宝宝可梦的初始相遇信息由 bot 按版本默认填入。"), page);
        note->setWordWrap(true);
        g->addWidget(note, 5, 0, 1, 4);
        g->setRowStretch(6, 1);
        m_pages->addWidget(page);
    }

    // ===== page 4: received from the game save =====
    {
        QWidget *page = new QWidget(this);
        QVBoxLayout *v = new QVBoxLayout(page);
        v->setContentsMargins(12, 12, 12, 12);
        QHBoxLayout *row = new QHBoxLayout();
        row->addWidget(new QLabel("文件", page));
        m_recvPath = new QLabel(page);
        m_recvPath->setTextInteractionFlags(Qt::TextSelectableByMouse);
        m_recvPath->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        row->addWidget(m_recvPath, 1);
        QPushButton *bRefresh = new QPushButton("刷新", page);
        QPushButton *bCopy = new QPushButton(QString::fromUtf8("选中项收进仓库"), page);
        row->addWidget(bRefresh);
        row->addWidget(bCopy);
        v->addLayout(row);
        QHBoxLayout *body = new QHBoxLayout();
        m_recvList = new QListWidget(page);
        m_recvList->setMaximumWidth(230);
        m_recvList->setContextMenuPolicy(Qt::CustomContextMenu);
        body->addWidget(m_recvList);
        m_recvDetail = new QPlainTextEdit(page);
        m_recvDetail->setReadOnly(true);
        m_recvDetail->setFont(QFont("Consolas", 10));
        body->addWidget(m_recvDetail, 1);
        v->addLayout(body, 1);
        connect(bRefresh, &QPushButton::clicked, this, &MainWindow::onReceivedRefresh);
        connect(bCopy, &QPushButton::clicked, this, &MainWindow::onReceivedCopy);
        connect(m_recvList, &QListWidget::currentRowChanged, this, &MainWindow::onReceivedSelectionChanged);
        connect(m_recvList, &QWidget::customContextMenuRequested, this, &MainWindow::onReceivedContextMenu);
        m_pages->addWidget(page);
    }

    connect(m_tabs, &QListWidget::currentRowChanged, m_pages, &QStackedWidget::setCurrentIndex);

    // ---------- log ----------
    m_log = new QPlainTextEdit(this);
    m_log->setReadOnly(true);
    m_log->setMaximumBlockCount(4000);
    m_log->setFont(QFont("Consolas", 9));
    m_log->setStyleSheet("QPlainTextEdit { background:#101010; color:#9be89b; }");
    m_log->setMaximumHeight(110);
    root->addWidget(m_log);

    // ---------- data setup ----------
    buildSpeciesCombo();
    buildMoveCombos();
    buildItemCombo();
    m_party->setText(m_defaultParty);
    m_storage.resize(kStorageCap);
    for (int i = 0; i < kStorageCap; i++)
        m_storage[i] = EmptySlot();
    m_loading = true;
    loadPartyFile(m_defaultParty);
    loadStorageFile(storagePath());
    m_slot->setCurrentIndex(0);
    m_curSlot = 0;
    m_curRange = 0;
    showSlot(0);
    m_loading = false;

    connect(m_slot, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &MainWindow::onSlotChanged);
    connect(m_range, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &MainWindow::onRangeChanged);
    connect(m_mode, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &MainWindow::onModeChanged);
    connect(m_tabs, &QListWidget::currentRowChanged, this, [this](int row) {
        if (row == 4)
            refreshReceived(true);
    });
    connect(m_start, &QPushButton::clicked, this, &MainWindow::onStart);
    connect(m_stop, &QPushButton::clicked, this, &MainWindow::onStop);
    connect(m_species, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &MainWindow::onSpeciesEdited);
    connect(m_species, &QComboBox::editTextChanged, this, &MainWindow::onSpeciesEdited);
    for (int i = 0; i < 6; i++)
    {
        connect(m_iv[i], QOverload<int>::of(&QSpinBox::valueChanged), this, &MainWindow::onDerivedChanged);
        connect(m_ev[i], QOverload<int>::of(&QSpinBox::valueChanged), this, &MainWindow::onDerivedChanged);
    }
    connect(m_level, QOverload<int>::of(&QSpinBox::valueChanged), this, &MainWindow::onDerivedChanged);
    connect(m_nature, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &MainWindow::onDerivedChanged);
    connect(m_shiny, &QCheckBox::toggled, this, &MainWindow::onDerivedChanged);
    connect(m_otid, &QLineEdit::textChanged, this, &MainWindow::onDerivedChanged);
    for (int i = 0; i < 4; i++)
        connect(m_move[i], &QComboBox::currentTextChanged, this, &MainWindow::onDerivedChanged);
    connect(m_use, &QCheckBox::toggled, this, [this](bool) { commitEditorSlot(); });
    onModeChanged(m_mode->currentIndex());

    appendLog(QString("bot: %1").arg(m_botExe));
    appendLog(QString("party: %1").arg(m_defaultParty));
    appendLog(QString("data: species=%1 moves=%2 items=%3 abilities=%4")
                  .arg(m_speciesData.size()).arg(m_moves.size()).arg(m_items.size()).arg(m_abilities.size()));
    if (slotIsFilled(m_storage[kStorageDeleteSlot]))
        appendLog(QString::fromUtf8("仓库普通格已满：原先在最后一格的精灵暂时保留，腾出一个空位后会自动迁移"));

    refreshBoxGrid();
    m_recvTimer = new QTimer(this);
    connect(m_recvTimer, &QTimer::timeout, this, &MainWindow::onReceivedRefresh);
    m_recvTimer->start(1000);
    refreshReceived(true);
    processTradeSwaps();

    {
        QStringList args = QCoreApplication::arguments();
        int di = args.indexOf("--smoke-out");
        if (di >= 0 && di + 1 < args.size())
        {
            QFile sf(args[di + 1]);
            if (sf.open(QIODevice::WriteOnly | QIODevice::Truncate))
            {
                QStringList abil;
                for (int i = 0; i < m_ability->count(); i++)
                    abil << m_ability->itemText(i);
                QStringList stats;
                for (int i = 0; i < 6; i++)
                    stats << m_statValue[i]->text();
                QStringList st;
                for (int i = 0; i < m_storage.size(); i++)
                    if (m_storage[i].enabled && !m_storage[i].species.isEmpty())
                        st << QString("%1:%2").arg(i).arg(m_storage[i].species);
                QStringList rl;
                for (const RecvMon &rm : m_recvMons)
                    if (rm.valid)
                        rl << QString("%1:%2:lv%3:ab%4").arg(rm.slot).arg(rm.speciesId).arg(rm.level).arg(rm.abilityNum);
                QStringList rp;
                for (const RecvMon &rm : m_recvMons)
                    if (rm.valid)
                        rp << QString("%1:%2:%3:%4").arg(rm.pid, 0, 16).arg(rm.otId, 0, 16).arg(rm.exp).arg(rm.checksumOk ? 1 : 0);
                QString recvFirst = m_recvDetail->toPlainText().split('\n').value(0);
                QString s = QString("speciesText=%1\nabilityText=%2\nabilityItems=%3\ntype=%4\negg=%5\nbase=%6\nnick=%7\nmove1=%8\nitem=%9\nnatureText=%10\nstats=%11\nstorageCount=%12\nstorageItems=%13\nrecvCount=%14\nrecvSelected=%15\nrecvList=%16\nrecvFirst=%17\nrecvRaw=%18\n")
                                .arg(m_species->currentText())
                                .arg(m_ability->currentText())
                                .arg(abil.join("|"))
                                .arg(m_typeLabel->text())
                                .arg(m_eggLabel->text())
                                .arg(m_baseLabel->text())
                                .arg(m_nick->text())
                                .arg(m_move[0]->currentText())
                                .arg(m_item->currentText())
                                .arg(m_nature->currentText())
                                .arg(stats.join(" "))
                                .arg(st.count())
                                .arg(st.join("|"))
                                .arg(m_recvMons.size())
                                .arg(m_recvSelected)
                                .arg(rl.join("|"))
                                .arg(recvFirst)
                                .arg(rp.join("|"));
                sf.write(s.toUtf8());
                sf.close();
            }
        }
    }
}

void MainWindow::onDerivedChanged()
{
    if (m_loading)
        return;
    updateDerived();
    commitEditorSlot();
}

int main(int argc, char **argv)
{
    QApplication app(argc, argv);
    QCoreApplication::setOrganizationName("pokeemerald");
    QCoreApplication::setApplicationName("trade_bot_gui");
    MainWindow w;
    w.show();
    if (app.arguments().contains("--smoke"))
        QTimer::singleShot(300, &app, &QCoreApplication::quit);
    return app.exec();
}

#include "main.moc"
