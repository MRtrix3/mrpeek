#ifndef __VT_CODES_H__
#define __VT_CODES_H__

#include <sstream>
#include "mrtrix.h"
#include "debug.h"

#define VT_READ_BUFSIZE 1024

namespace MR {
  namespace VT {

    constexpr const char* ClearScreen = "\x1b[2J";
    constexpr const char* ClearToEndOfScreen = "\x1b[J";
    constexpr const char* AlternateScreen = "\x1b[?1049h";
    constexpr const char* MainScreen = "\x1b[?1049l";
    constexpr const char* SaveScreen = "\x1b[?47h";
    constexpr const char* RestoreScreen = "\x1b[?47l";
    constexpr const char* CursorHome = "\x1b[H";
    constexpr const char* ClearLine = "\x1b[2K";
    constexpr const char* ClearLineFromCursorRight = "\x1b[0K";

    constexpr const char* CursorOff = "\x1b[?25l";
    constexpr const char* CursorOn = "\x1b[?25h";
    constexpr const char* SaveCursor = "\x1b" "7";
    constexpr const char* RestoreCursor = "\x1b" "8";

    constexpr const char* TextUnderscore = "\x1b[4m";
    constexpr const char* TextForegroundYellow = "\x1b[33m";
    constexpr const char* TextForegroundCyan = "\x1b[36m";
    constexpr const char* TextReset = "\x1b[0m";

    constexpr const char* MouseTrackingOn = "\x1b[?1002h";
    constexpr const char* MouseTrackingOff = "\x1b[?1002l";
    constexpr const char* MouseSGROn = "\x1b[?1006h";
    constexpr const char* MouseSGROff = "\x1b[?1006l";
    constexpr const char* MouseSGRPixelOn = "\x1b[?1016h";
    constexpr const char* MouseSGRPixelOff = "\x1b[?1016l";
    constexpr const char* QueryMouseSGR = "\x1b[?1006$p";
    constexpr const char* QueryMouseSGRPixel = "\x1b[?1016$p";

    constexpr const char* UpDownArrow = "\u2194";
    constexpr const char* LeftRightArrow = "\u2195";
    constexpr const char* DoubleLeftRightArrow = "\u21d4";

    constexpr const char* RequestCursorPosition = "\x1b[6n";
    constexpr const char* QueryIsSixelSupported = "\x1b[c";
    constexpr const char* QueryCellSize = "\x1b[16t";

    constexpr char Escape = '\x1b';
    constexpr char CtrlC = '\x03';
    constexpr char Tab = '\t';
    constexpr char CarriageReturn = '\r';
    constexpr char Backspace = '\x7F';
    constexpr int Up = 0x0141;
    constexpr int Down = 0x0142;
    constexpr int Right = 0x0143;
    constexpr int Left = 0x0144;
    constexpr int CSImask = 0x0100;
    constexpr int ShiftTab = CSImask | 'Z';
    constexpr int MouseEvent = 0x1000;
    constexpr int FunctionKey = 0x2000;
    constexpr int DECRPM = 0x3000;
    constexpr int ShiftMask = 0x10000;
    constexpr int AltMask   = 0x20000;
    constexpr int CtrlMask  = 0x40000;

    enum MouseMode {
      MouseModeX10,
      MouseModeSGRCell,
      MouseModeSGRPixel
    };

    MouseMode mouse_mode ();
    int cell_width ();
    int cell_height ();
    int term_rows ();
    int term_cols ();

    struct LogEntry {
      int type;
      std::string msg;
    };

    const std::vector<LogEntry>& log_messages ();
    std::string format_log_entry (const LogEntry& entry, int max_cols = 0);

    enum MouseButton {
      MouseLeft, MouseMiddle, MouseRight,
      MouseRelease, MouseWheelUp, MouseWheelDown, MouseWheelLeft, MouseWheelRight,
      MouseMoveLeft, MouseMoveMiddle, MouseMoveRight, MouseUnknown
    };

    constexpr inline int Ctrl (int c) { return c & 0x1F; }
    constexpr inline bool mouse_modifier (int c) { return c & 0x1C; }
    inline MouseButton mouse_button (int c)
    {
      switch (c & 0x63) {
        case 0x00: return MouseLeft;
        case 0x01: return MouseMiddle;
        case 0x02: return MouseRight;
        case 0x03: return MouseRelease;
        case 0x20: return MouseMoveLeft;
        case 0x21: return MouseMoveMiddle;
        case 0x22: return MouseMoveRight;
        case 0x40: return MouseWheelUp;
        case 0x41: return MouseWheelDown;
        case 0x42: return MouseWheelLeft;
        case 0x43: return MouseWheelRight;
        default:
          WARN (MR::printf ("unexpected mouse button: 0x%02x", c & 0x63));
          return MouseUnknown;
      }
    }


    inline std::string position_cursor_at (int row, int column)
    { return MR::printf ("\x1b[%d;%dH", row, column); }

    inline std::string move_cursor (int direction, int n)
    {
      char d=0;
      switch (direction) {
        case Up:    d = 'A'; break;
        case Down:  d = 'B'; break;
        case Left:  d = 'D'; break;
        case Right: d = 'C'; break;
        default: assert (0 /* invalid cursor direction */);
      }
      return MR::printf ("\x1b[%d", n)+d;
    }
    inline std::string position_cursor_at_col (int col)
    { return MR::printf ("\x1b[%dG", col); }


    void enter_raw_mode();
    void exit_raw_mode();



    class EventLoop
    {
      public:
        class CallBack {
          public:
            virtual bool operator() (int event, const std::vector<int>& param) = 0;
        };


        EventLoop (CallBack& callback) :
          callback (callback), current_char (0), nread (0) { }

        void run ();
      private:
        CallBack& callback;
        uint8_t buf[VT_READ_BUFSIZE];
        int current_char, nread;
        std::vector<int> param;

        uint8_t next() {
          ++current_char;
          if (current_char >= nread)
            fill_buffer();
          return buf[current_char];
        }

        void fill_buffer ();
        bool esc ();
        bool CSI ();
        bool OSC ();
        bool mouse ();
    };


  }
};


#endif

