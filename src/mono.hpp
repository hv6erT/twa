#pragma once

namespace twa {

inline constexpr const char* mono = R"json({
  "description": "Black and white",
  "styles": {
    "twa.normal": {},
    "twa.frame": {},
    "twa.frame.title": {
      "bold": true
    },
    "twa.scroll": {},
    "twa.scroll.thumb": {},
    "twa.scroll.focus": {},
    "twa.scroll.thumb.focus": {},
    "twa.panel": {},
    "twa.panel.title": {},
    "twa.panel.focus": {},
    "twa.panel.focus.title": {
      "reverse": true
    },
    "twa.panel.status": {},
    "twa.state.tidy": {},
    "twa.state.certain": {
      "bold": true
    },
    "twa.state.proposed": {
      "bold": true
    },
    "twa.state.doubtful": {
      "bold": true
    },
    "twa.state.clashing": {
      "bold": true
    },
    "twa.state.unknown": {},
    "twa.state.pending": {},
    "twa.file.queued": {
      "faint": true
    },
    "twa.step.moved": {},
    "twa.step.new": {},
    "twa.step.binned": {
      "bold": true
    },
    "twa.plan.file": {},
    "twa.confidence.full": {
      "mono": {},
      "16": {
        "foreground": "black",
        "background": "brightgreen"
      },
      "256": {
        "foreground": "color16",
        "background": "color77"
      },
      "rgb": {
        "foreground": "#000000",
        "background": "#5cc46f"
      }
    },
    "twa.confidence.high": {
      "mono": {},
      "16": {
        "foreground": "black",
        "background": "green"
      },
      "256": {
        "foreground": "color16",
        "background": "color150"
      },
      "rgb": {
        "foreground": "#000000",
        "background": "#a6d96a"
      }
    },
    "twa.confidence.medium": {
      "mono": {},
      "16": {
        "foreground": "black",
        "background": "yellow"
      },
      "256": {
        "foreground": "color16",
        "background": "color221"
      },
      "rgb": {
        "foreground": "#000000",
        "background": "#f2c94c"
      }
    },
    "twa.confidence.low": {
      "mono": {
        "bold": true
      },
      "16": {
        "foreground": "black",
        "background": "brown"
      },
      "256": {
        "foreground": "color16",
        "background": "color215"
      },
      "rgb": {
        "foreground": "#000000",
        "background": "#f59a4a"
      }
    },
    "twa.confidence.minimal": {
      "mono": {
        "bold": true,
        "under": true
      },
      "16": {
        "foreground": "white",
        "background": "red"
      },
      "256": {
        "foreground": "color16",
        "background": "color167"
      },
      "rgb": {
        "foreground": "#000000",
        "background": "#e5534b"
      }
    },
    "twa.confidence.full.dots": {
      "mono": {
        "bold": true
      },
      "16": {
        "foreground": "brightgreen"
      },
      "256": {
        "foreground": "color77"
      },
      "rgb": {
        "foreground": "#5cc46f"
      }
    },
    "twa.confidence.high.dots": {
      "mono": {
        "bold": true
      },
      "16": {
        "foreground": "green"
      },
      "256": {
        "foreground": "color150"
      },
      "rgb": {
        "foreground": "#a6d96a"
      }
    },
    "twa.confidence.medium.dots": {
      "mono": {},
      "16": {
        "foreground": "yellow"
      },
      "256": {
        "foreground": "color221"
      },
      "rgb": {
        "foreground": "#f2c94c"
      }
    },
    "twa.confidence.low.dots": {
      "mono": {},
      "16": {
        "foreground": "brown"
      },
      "256": {
        "foreground": "color215"
      },
      "rgb": {
        "foreground": "#f59a4a"
      }
    },
    "twa.confidence.minimal.dots": {
      "mono": {},
      "16": {
        "foreground": "red"
      },
      "256": {
        "foreground": "color167"
      },
      "rgb": {
        "foreground": "#e5534b"
      }
    },
    "twa.candidates.heading": {
      "bold": true
    },
    "twa.candidates.aside": {
      "bold": true
    },
    "twa.candidates.offer": {},
    "twa.candidates.year": {},
    "twa.candidates.title": {
      "bold": true
    },
    "twa.candidates.facts": {},
    "twa.candidates.frame": {},
    "twa.candidates.warning": {
      "bold": true
    },
    "twa.candidates.sure.full": {
      "bold": true
    },
    "twa.candidates.sure.high": {
      "bold": true
    },
    "twa.candidates.sure.medium": {},
    "twa.candidates.sure.low": {},
    "twa.candidates.sure.minimal": {},
    "twa.clash.head": {
      "bold": true
    },
    "twa.clash.better": {
      "bold": true
    },
    "twa.clash.lead": {
      "bold": true
    },
    "twa.clash.warning": {
      "bold": true
    },
    "twa.clash.whence": {},
    "twa.clash.label": {},
    "twa.clash.value": {},
    "twa.clash.worse": {},
    "twa.clash.said": {},
    "twa.clash.good": {},
    "twa.clash.bad": {
      "bold": true,
      "under": true
    },
    "twa.table": {},
    "twa.table.head": {
      "bold": true
    },
    "twa.table.focus": {
      "reverse": true
    },
    "twa.table.mark": {
      "bold": true
    },
    "twa.table.mark.focus": {
      "reverse": true,
      "bold": true
    },
    "twa.hint": {
      "faint": true
    },
    "twa.hint.button": {
      "reverse": true
    },
    "twa.plan.group": {
      "bold": true
    },
    "twa.setting": {},
    "twa.setting.plain": {
      "faint": true
    },
    "twa.setting.label.focus": {
      "bold": true
    },
    "twa.setting.heading": {
      "bold": true
    },
    "twa.setting.rule": {},
    "twa.setting.changed": {
      "bold": true
    },
    "twa.setting.advice": {
      "bold": true
    },
    "twa.setting.flag": {
      "bold": true
    },
    "twa.options.match": {
      "faint": true
    },
    "twa.about.name": {
      "bold": true
    },
    "twa.about.tab": {},
    "twa.about.tab.current": {
      "bold": true
    },
    "twa.about.source": {
      "bold": true
    },
    "twa.about.license": {},
    "twa.about.address": {},
    "twa.command": {},
    "twa.menubar": {},
    "twa.menubar.focus": {
      "reverse": true
    },
    "twa.menubar.key": {
      "bold": true
    },
    "twa.menu": {},
    "twa.menu.focus": {
      "reverse": true
    },
    "twa.menu.key": {
      "bold": true
    },
    "twa.menu.disabled": {
      "faint": true
    },
    "twa.legend.tag": {
      "reverse": true
    },
    "twa.legend.text": {},
    "twa.legend.disabled": {
      "faint": true
    },
    "twa.message.title": {
      "bold": true
    },
    "twa.message.button.focus": {
      "reverse": true
    },
    "twa.error.title": {
      "bold": true
    },
    "twa.error.button.focus": {
      "reverse": true
    },
    "twa.viewer": {},
    "twa.link": {
      "under": true
    },
    "twa.link.focus": {
      "under": true,
      "reverse": true
    },
    "twa.found": {
      "reverse": true
    },
    "twa.image": {},
    "twa.status": {
      "reverse": true
    }
  },
  "glyphs": {
    "twa.setting.changed": {
      "ascii": "*",
      "unicode": "•"
    },
    "twa.chooser.mark": {
      "ascii": ">",
      "unicode": "▸"
    },
    "twa.options.current": {
      "ascii": ">",
      "unicode": "›"
    },
    "twa.plan.folded": {
      "ascii": "+",
      "unicode": "▸"
    },
    "twa.plan.unfolded": {
      "ascii": "-",
      "unicode": "▾"
    },
    "twa.confidence.dot.full": {
      "ascii": "*",
      "unicode": "●"
    },
    "twa.confidence.dot.empty": {
      "ascii": ".",
      "unicode": "○"
    },
    "twa.clash.lead": {
      "ascii": "^",
      "unicode": "▲"
    },
    "twa.line.thin.upper.left": {
      "ascii": "+",
      "unicode": "┌"
    },
    "twa.line.thin.upper.right": {
      "ascii": "+",
      "unicode": "┐"
    },
    "twa.line.thin.lower.left": {
      "ascii": "+",
      "unicode": "└"
    },
    "twa.line.thin.lower.right": {
      "ascii": "+",
      "unicode": "┘"
    },
    "twa.line.thin.across": {
      "ascii": "-",
      "unicode": "─"
    },
    "twa.line.thin.upright": {
      "ascii": "|",
      "unicode": "│"
    },
    "twa.line.thin.left.joint": {
      "ascii": "+",
      "unicode": "├"
    },
    "twa.line.thin.right.joint": {
      "ascii": "+",
      "unicode": "┤"
    },
    "twa.line.twin.upper.left": {
      "ascii": "#",
      "unicode": "╔"
    },
    "twa.line.twin.upper.right": {
      "ascii": "#",
      "unicode": "╗"
    },
    "twa.line.twin.lower.left": {
      "ascii": "#",
      "unicode": "╚"
    },
    "twa.line.twin.lower.right": {
      "ascii": "#",
      "unicode": "╝"
    },
    "twa.line.twin.across": {
      "ascii": "=",
      "unicode": "═"
    },
    "twa.line.twin.upright": {
      "ascii": "#",
      "unicode": "║"
    },
    "twa.line.twin.left.joint": {
      "ascii": "#",
      "unicode": "╠"
    },
    "twa.line.twin.right.joint": {
      "ascii": "#",
      "unicode": "╣"
    },
    "twa.line.thick.upper.left": {
      "ascii": "+",
      "unicode": "┏"
    },
    "twa.line.thick.upper.right": {
      "ascii": "+",
      "unicode": "┓"
    },
    "twa.line.thick.lower.left": {
      "ascii": "+",
      "unicode": "┗"
    },
    "twa.line.thick.lower.right": {
      "ascii": "+",
      "unicode": "┛"
    },
    "twa.line.thick.across": {
      "ascii": "-",
      "unicode": "━"
    },
    "twa.line.thick.upright": {
      "ascii": "|",
      "unicode": "┃"
    },
    "twa.line.thick.left.joint": {
      "ascii": "+",
      "unicode": "┣"
    },
    "twa.line.thick.right.joint": {
      "ascii": "+",
      "unicode": "┫"
    },
    "twa.about.left": {
      "ascii": "<",
      "unicode": "◀"
    },
    "twa.about.right": {
      "ascii": ">",
      "unicode": "▶"
    },
    "twa.scroll.thumb": {
      "ascii": "#",
      "unicode": "█"
    },
    "twa.scroll.track.upright": {
      "ascii": "|",
      "unicode": "│"
    },
    "twa.scroll.track.across": {
      "ascii": "-",
      "unicode": "─"
    },
    "twa.panel.sort.up": {
      "ascii": "'",
      "unicode": "↑"
    },
    "twa.panel.sort.down": {
      "ascii": ".",
      "unicode": "↓"
    },
    "twa.panel.hidden.shown": {
      "ascii": ".",
      "unicode": "•"
    },
    "twa.panel.hidden.hidden": {
      "ascii": ".",
      "unicode": "○"
    },
    "twa.panel.history.prev": {
      "ascii": "<",
      "unicode": "«"
    },
    "twa.panel.history.next": {
      "ascii": ">",
      "unicode": "»"
    },
    "twa.panel.history.list": {
      "ascii": "^",
      "unicode": "↕"
    },
    "twa.panel.name.left": "{",
    "twa.panel.name.right": "}",
    "twa.elide": {
      "ascii": "~",
      "unicode": "…"
    },
    "twa.diff.closed": {
      "ascii": ">",
      "unicode": "▸"
    },
    "twa.diff.open": {
      "ascii": "v",
      "unicode": "▾"
    },
    "twa.editor.window.full": "*",
    "twa.editor.window.close": "X",
    "twa.state.tidy": {
      "ascii": "=",
      "unicode": "✓"
    },
    "twa.state.certain": {
      "ascii": "+",
      "unicode": "●"
    },
    "twa.state.proposed": {
      "ascii": "*",
      "unicode": "◇"
    },
    "twa.state.doubtful": "?",
    "twa.state.clashing": "!",
    "twa.state.unknown": {
      "ascii": ".",
      "unicode": "·"
    },
    "twa.state.pending": {
      "ascii": "~",
      "unicode": "…"
    },
    "twa.step.moved": {
      "ascii": ">",
      "unicode": "→"
    },
    "twa.step.new": "+",
    "twa.step.binned": {
      "ascii": "x",
      "unicode": "×"
    }
  }
})json";

}
