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
    "twa.panel.scroll": {},
    "twa.panel.scroll.thumb": {},
    "twa.panel.scroll.focus": {},
    "twa.panel.scroll.thumb.focus": {},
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
    "twa.review.aside": {},
    "twa.review.source": {},
    "twa.file.queued": {
      "faint": true
    },
    "twa.step.moved": {},
    "twa.step.new": {},
    "twa.step.binned": {
      "bold": true
    },
    "twa.plan.file": {},
    "twa.meter.full": {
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
    "twa.meter.high": {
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
    "twa.meter.medium": {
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
    "twa.meter.low": {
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
    "twa.meter.minimal": {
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
    "twa.meter.guess": {},
    "twa.meter.empty": {
      "faint": true
    },
    "twa.meter.beam": {
      "bold": true
    },
    "twa.meter.trail": {},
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
    "twa.warning": {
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
    "twa.tab": {},
    "twa.tab.current": {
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
    "twa.keybar.tag": {
      "reverse": true
    },
    "twa.keybar.text": {},
    "twa.keybar.disabled": {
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
    "twa.info.rule": {},
    "twa.info.head": {
      "bold": true
    },
    "twa.info.badge": {
      "bold": true
    },
    "twa.info.label": {},
    "twa.info.aside": {},
    "twa.info.strong": {
      "bold": true
    },
    "twa.info.change": {
      "under": true
    },
    "twa.info.chosen": {
      "reverse": true
    },
    "twa.info.outline": {},
    "twa.info.frame": {
      "bold": true
    },
    "twa.info.inside": {},
    "twa.info.size": {
      "bold": true
    },
    "twa.info.sample": {
      "reverse": true
    },
    "twa.info.cd": {
      "reverse": true,
      "bold": true
    },
    "twa.info.bar": {},
    "twa.info.dot": {},
    "twa.info.pill": {
      "reverse": true
    },
    "twa.info.warn": {
      "bold": true
    },
    "twa.info.yes": {},
    "twa.info.no": {},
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
    "twa.meter.lit": {
      "ascii": "#",
      "unicode": "▬"
    },
    "twa.meter.guess": {
      "ascii": "=",
      "unicode": "─"
    },
    "twa.meter.empty": {
      "ascii": ".",
      "unicode": "▬"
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
    "twa.tab.left": {
      "ascii": "<",
      "unicode": "◀"
    },
    "twa.tab.right": {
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
    "twa.panel.scroll.thumb": {
      "ascii": "#",
      "unicode": "█"
    },
    "twa.panel.scroll.track.upright": {
      "ascii": "|",
      "unicode": "│"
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
    "twa.state.pending.0": {
      "ascii": "|",
      "unicode": "⠋"
    },
    "twa.state.pending.1": {
      "ascii": "/",
      "unicode": "⠙"
    },
    "twa.state.pending.2": {
      "ascii": "-",
      "unicode": "⠹"
    },
    "twa.state.pending.3": {
      "ascii": "\\",
      "unicode": "⠸"
    },
    "twa.state.pending.4": {
      "ascii": "|",
      "unicode": "⠼"
    },
    "twa.state.pending.5": {
      "ascii": "/",
      "unicode": "⠴"
    },
    "twa.state.pending.6": {
      "ascii": "-",
      "unicode": "⠦"
    },
    "twa.state.pending.7": {
      "ascii": "\\",
      "unicode": "⠧"
    },
    "twa.state.pending.8": {
      "ascii": "|",
      "unicode": "⠇"
    },
    "twa.state.pending.9": {
      "ascii": "/",
      "unicode": "⠏"
    },
    "twa.outcome.brought": {
      "ascii": "+",
      "unicode": "✓"
    },
    "twa.outcome.lacking": "!",
    "twa.outcome.present": "=",
    "twa.outcome.skipped": {
      "ascii": "x",
      "unicode": "✗"
    },
    "twa.outcome.outside": {
      "ascii": "o",
      "unicode": "○"
    },
    "twa.outcome.stopped": {
      "ascii": "-",
      "unicode": "⊘"
    },
    "twa.outcome.undone": {
      "ascii": "<",
      "unicode": "↶"
    },
    "twa.outcome.stranded": "!",
    "twa.outcome.later": {
      "ascii": "v",
      "unicode": "↓"
    },
    "twa.step.moved": {
      "ascii": ">",
      "unicode": "→"
    },
    "twa.step.new": "+",
    "twa.step.binned": {
      "ascii": "x",
      "unicode": "×"
    },
    "twa.info.rule": {
      "ascii": "-",
      "unicode": "─"
    },
    "twa.info.outline.across": {
      "ascii": "-",
      "unicode": "┄"
    },
    "twa.info.outline.upright": {
      "ascii": ":",
      "unicode": "┆"
    },
    "twa.info.bar.full": {
      "ascii": "#",
      "unicode": "█"
    },
    "twa.info.bar.1": {
      "ascii": " ",
      "unicode": "▏"
    },
    "twa.info.bar.2": {
      "ascii": " ",
      "unicode": "▎"
    },
    "twa.info.bar.3": {
      "ascii": " ",
      "unicode": "▍"
    },
    "twa.info.bar.4": {
      "ascii": "#",
      "unicode": "▌"
    },
    "twa.info.bar.5": {
      "ascii": "#",
      "unicode": "▋"
    },
    "twa.info.bar.6": {
      "ascii": "#",
      "unicode": "▊"
    },
    "twa.info.bar.7": {
      "ascii": "#",
      "unicode": "▉"
    },
    "twa.info.spark.1": {
      "ascii": "_",
      "unicode": "▁"
    },
    "twa.info.spark.2": {
      "ascii": ".",
      "unicode": "▂"
    },
    "twa.info.spark.3": {
      "ascii": ".",
      "unicode": "▃"
    },
    "twa.info.spark.4": {
      "ascii": "-",
      "unicode": "▄"
    },
    "twa.info.spark.5": {
      "ascii": "-",
      "unicode": "▅"
    },
    "twa.info.spark.6": {
      "ascii": "=",
      "unicode": "▆"
    },
    "twa.info.spark.7": {
      "ascii": "#",
      "unicode": "▇"
    },
    "twa.info.spark.8": {
      "ascii": "#",
      "unicode": "█"
    },
    "twa.info.stack": {
      "ascii": "=",
      "unicode": "━"
    },
    "twa.info.dot": {
      "ascii": "o",
      "unicode": "●"
    },
    "twa.info.times": {
      "ascii": "x",
      "unicode": "×"
    },
    "twa.info.yes": {
      "ascii": "+",
      "unicode": "✓"
    },
    "twa.info.no": {
      "ascii": "-",
      "unicode": "—"
    },
    "twa.info.pointer": {
      "ascii": ">",
      "unicode": "▸"
    }
  }
})json";

}
