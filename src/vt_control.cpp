#include <iostream>
#include <unistd.h>
#include <thread>

#ifndef MRTRIX_WINDOWS
# include <termios.h>
# include <poll.h>
# include <sys/ioctl.h>
#endif


#include "app.h"
#include "exception.h"
#include "vt_control.h"
#include "debug.h"
#include "mrtrix.h"
#include "signal_handler.h"


// implementation mostly gleaned from various sites, particularly:
// https://www.man7.org/linux/man-pages/man4/console_codes.4.html

// implementation currently ignores a lot of the possible control sequences#
// it is hoped that these would only be produced as output to the terminal, rather
// than received as input to the application...


namespace MR {
  namespace VT {



    namespace {
#ifndef MRTRIX_WINDOWS
      struct termios orig_termios;
#endif
      MouseMode current_mouse_mode = MouseModeX10;
      int term_cell_width = 0;
      int term_cell_height = 0;
      bool in_raw_mode = false;
      bool stderr_is_tty = false;
      void (*orig_report_func) (const std::string& msg, int type) = nullptr;
      std::vector<LogEntry> captured_logs;

      void vt_report_to_user_func (const std::string& msg, int type)
      {
        captured_logs.push_back ({ type, msg });
        if (!stderr_is_tty && orig_report_func) {
          orig_report_func (msg, type);
          return;
        }
        if (type == 1 && App::fail_on_warn)
          throw Exception ("terminating due to request to fail on warning");
      }

      void restore_terminal_on_signal ()
      {
        if (!in_raw_mode)
          return;
        in_raw_mode = false;
#ifndef MRTRIX_WINDOWS
        tcsetattr (STDIN_FILENO, TCSAFLUSH, &orig_termios);
#endif
        constexpr const char seq[] = "\x1b[?1049l\x1b[?25h\x1b[?1016l\x1b[?1006l\x1b[?1002l";
        if (write (STDOUT_FILENO, seq, sizeof(seq) - 1) < 0) { }
      }

      void init_mouse_mode ()
      {
        current_mouse_mode = MouseModeX10;
        term_cell_width = 0;
        term_cell_height = 0;
#ifndef MRTRIX_WINDOWS
        DEBUG ("probing terminal for SGR pixel mouse mode (1016), SGR cell mouse mode (1006), and cell size...");
        int status_1016 = -1;
        int status_1006 = -1;

        struct CallBack : public EventLoop::CallBack
        {
          CallBack (int& s1016, int& s1006, int& cw, int& ch) :
            s1016 (s1016), s1006 (s1006), cw (cw), ch (ch), sent (false) { }
          bool operator() (int event, const std::vector<int>& param) override {
            if (!event) {
              if (!sent) {
                sent = true;
                // Enable 1006 then 1016, query both via DECRQM, query cell pixel size (CSI 16t),
                // and terminate with Primary DA (\x1b[c) so terminals without DECRQM/XTWINOPS
                // still respond immediately:
                std::cout << MouseSGROn << MouseSGRPixelOn
                          << QueryMouseSGRPixel << QueryMouseSGR
                          << QueryCellSize
                          << QueryIsSixelSupported;
                std::cout.flush();
              }
              return true;
            }
            if (event == DECRPM && param.size() >= 2) {
              DEBUG ("DECRPM response: mode=" + str(param[0]) + ", status=" + str(param[1]));
              if (param[0] == 1016)
                s1016 = param[1];
              else if (param[0] == 1006)
                s1006 = param[1];
              return true;
            }
            if (event == (CSImask | 't') && param.size() >= 3 && param[0] == 6) {
              ch = param[1];
              cw = param[2];
              DEBUG ("terminal cell size from CSI 16t: " + str(cw) + "x" + str(ch) + " px");
              return true;
            }
            if (event == (CSImask | 'c')) {
              DEBUG ("DA1 sentinel received; finishing mouse mode probe");
              return false;
            }
            return event != 'q' && event != CtrlC;
          }
          int& s1016;
          int& s1006;
          int& cw;
          int& ch;
          bool sent;
        } callback (status_1016, status_1006, term_cell_width, term_cell_height);

        EventLoop (callback).run();

        if (term_cell_width <= 0 || term_cell_height <= 0) {
          struct winsize ws;
          if (ioctl (STDOUT_FILENO, TIOCGWINSZ, &ws) == 0 &&
              ws.ws_col > 0 && ws.ws_row > 0 &&
              ws.ws_xpixel > 0 && ws.ws_ypixel > 0) {
            term_cell_width = std::round (double(ws.ws_xpixel) / ws.ws_col);
            term_cell_height = std::round (double(ws.ws_ypixel) / ws.ws_row);
            DEBUG ("terminal cell size from TIOCGWINSZ: " + str(term_cell_width) + "x" + str(term_cell_height) + " px");
          }
          else {
            DEBUG ("unable to determine terminal cell size in pixels");
          }
        }

        if (status_1016 == 1 || status_1016 == 3) {
          current_mouse_mode = MouseModeSGRPixel;
          DEBUG ("SGR pixel mouse mode (1016) supported and enabled (status=" + str(status_1016) + ")");
        }
        else if (status_1006 == 1 || status_1006 == 2 || status_1006 == 3) {
          std::cout << MouseSGRPixelOff << MouseSGROn;
          std::cout.flush();
          current_mouse_mode = MouseModeSGRCell;
          DEBUG ("SGR pixel mouse mode (1016) unsupported (status=" + str(status_1016) +
              "); falling back to SGR cell mouse mode (1006, status=" + str(status_1006) + ")");
        }
        else {
          std::cout << MouseSGRPixelOff << MouseSGROff;
          std::cout.flush();
          current_mouse_mode = MouseModeX10;
          DEBUG ("SGR mouse modes not confirmed via DECRQM (1016 status=" + str(status_1016) +
              ", 1006 status=" + str(status_1006) + "); using legacy X10 mouse mode (1002)");
        }
#endif
      }
    }


    MouseMode mouse_mode ()
    {
      return current_mouse_mode;
    }

    int cell_width ()
    {
#ifndef MRTRIX_WINDOWS
      if (term_cell_width <= 0) {
        struct winsize ws;
        if (ioctl (STDOUT_FILENO, TIOCGWINSZ, &ws) == 0 && ws.ws_col > 0 && ws.ws_xpixel > 0)
          term_cell_width = std::round (double(ws.ws_xpixel) / ws.ws_col);
      }
#endif
      return term_cell_width;
    }

    int cell_height ()
    {
#ifndef MRTRIX_WINDOWS
      if (term_cell_height <= 0) {
        struct winsize ws;
        if (ioctl (STDOUT_FILENO, TIOCGWINSZ, &ws) == 0 && ws.ws_row > 0 && ws.ws_ypixel > 0)
          term_cell_height = std::round (double(ws.ws_ypixel) / ws.ws_row);
      }
#endif
      return term_cell_height;
    }

    int term_rows ()
    {
#ifndef MRTRIX_WINDOWS
      struct winsize ws;
      if (ioctl (STDOUT_FILENO, TIOCGWINSZ, &ws) == 0 && ws.ws_row > 0)
        return ws.ws_row;
#endif
      return 0;
    }

    int term_cols ()
    {
#ifndef MRTRIX_WINDOWS
      struct winsize ws;
      if (ioctl (STDOUT_FILENO, TIOCGWINSZ, &ws) == 0 && ws.ws_col > 0)
        return ws.ws_col;
#endif
      return 0;
    }

    const std::vector<LogEntry>& log_messages ()
    {
      return captured_logs;
    }

    std::string format_log_entry (const LogEntry& entry, int max_cols)
    {
      const char* prefix = "";
      const char* colour = "";
      switch (entry.type) {
        case 0: prefix = "[ERROR] ";   colour = "\x1b[01;31m"; break;
        case 1: prefix = "[WARNING] "; colour = "\x1b[00;31m"; break;
        case 2: prefix = "[INFO] ";    colour = "\x1b[00;32m"; break;
        case 3: prefix = "[DEBUG] ";   colour = "\x1b[00;34m"; break;
        default: break;
      }

      std::string body = std::string (prefix) + entry.msg;
      for (char& ch : body)
        if (ch == '\n' || ch == '\r')
          ch = ' ';

      const std::string lead = App::NAME + ": ";
      if (max_cols > 0) {
        const size_t avail = (size_t(max_cols) > lead.size()) ? (size_t(max_cols) - lead.size()) : 0;
        if (body.size() > avail) {
          if (avail > 3)
            body = body.substr (0, avail - 3) + "...";
          else
            body = body.substr (0, avail);
        }
      }

      if (App::terminal_use_colour && colour[0])
        return lead + colour + body + TextReset;
      return lead + body;
    }


    void enter_raw_mode ()
    {
#ifndef MRTRIX_WINDOWS
      if (!isatty (STDOUT_FILENO))
        if (!freopen ("/dev/tty", "a", stdout))
          throw Exception ("failed to remap stdout to the terminal");

      if (!isatty (STDIN_FILENO))
        if (!freopen ("/dev/tty", "r", stdin))
          throw Exception ("failed to remap stdin to the terminal");

      stderr_is_tty = isatty (STDERR_FILENO);

      // enable raw mode:
      struct termios raw;
      tcgetattr(STDIN_FILENO, &raw);
      orig_termios = raw;
      raw.c_iflag &= ~(ICRNL | IXON);
      raw.c_oflag &= ~(OPOST);
      raw.c_lflag &= ~(ECHO | ICANON | IEXTEN | ISIG);
      raw.c_cc[VMIN] = 0;
      raw.c_cc[VTIME] = 0;
      tcsetattr(STDIN_FILENO, TCSAFLUSH, &raw);
#endif

      captured_logs.clear();
      orig_report_func = MR::report_to_user_func;
      MR::report_to_user_func = vt_report_to_user_func;
      in_raw_mode = true;

      SignalHandler::on_signal (restore_terminal_on_signal);

      std::cout << AlternateScreen << CursorOff << MouseTrackingOn;
      std::cout.flush();

      init_mouse_mode();
    }


    void exit_raw_mode ()
    {
      if (!in_raw_mode)
        return;
      in_raw_mode = false;

#ifndef MRTRIX_WINDOWS
      tcsetattr(STDIN_FILENO, TCSAFLUSH, &orig_termios);
#endif
      std::cout << MainScreen << CursorOn << MouseSGRPixelOff << MouseSGROff << MouseTrackingOff;
      std::cout.flush();

      if (orig_report_func) {
        MR::report_to_user_func = orig_report_func;
        orig_report_func = nullptr;
      }

      if (stderr_is_tty && !captured_logs.empty()) {
        const bool saved_fail_on_warn = App::fail_on_warn;
        App::fail_on_warn = false;
        for (const auto& entry : captured_logs)
          MR::report_to_user_func (entry.msg, entry.type);
        App::fail_on_warn = saved_fail_on_warn;
      }
      captured_logs.clear();
    }








    void EventLoop::run ()
    {
      while (true) {
        param.clear();
        uint8_t c = next();

        if (c == Escape) {
         if (!esc())
           return;
        }
        else if (c == 0x9B) {
          if (!CSI())
            return;
        }
        else if (!callback (c, param))
          return;
      }
    }




    bool EventLoop::esc ()
    {
      if (current_char+1 >= nread)
        return callback (Escape, param);

      uint8_t c = next();
      if (c == '[')
        return CSI();
      else if (c == ']')
        return OSC();
      else if (c == 'O') {
        c = next();
        return callback (FunctionKey + c - 'P', param);
      }
      else if (c == Escape) {
        if (!callback (Escape, param))
          return false;
        return esc();
      }
      return true;
    }



    bool EventLoop::CSI ()
    {
      uint8_t c = next();
      if (c == '[') {
        next();
        return true;
      }
      if (c == 'M')
        return mouse ();

      // Private-mode / parameter prefix byte (e.g. '?' in DA/DECRPM, '<' in SGR mouse):
      uint8_t prefix = 0;
      if (c == '?' || c == '<' || c == '>' || c == '=') {
        prefix = c;
        c = next();
      }

      uint8_t intermediate = 0;
      std::string buf;
      for (int n = 0; n < 256; ++n) {
        if (c >= '0' && c <= '9')
          buf.push_back (c);
        else if (c == ';') {
          param.push_back (buf.size() ? to<int>(buf) : 0);
          buf.clear();
        }
        else if (c >= 0x20 && c <= 0x2F) {
          // Intermediate byte(s) (e.g. '$' in DECRPM: CSI ? mode ; status $ y)
          if (buf.size()) {
            param.push_back (to<int>(buf));
            buf.clear();
          }
          intermediate = c;
        }
        else if (c == Escape) {
          param.clear();
          return esc();
        }
        else if ((c >= 0x07 && c <= 0x0F) || c == 0x7F) { /* Control characters - ignore */ }
        else if (c == 0x9B) { // CSI
          param.clear();
          return CSI();
        }
        else if (c == 0x18 || c == 0x1A) // abort
          return true;
        else {
          if (buf.size())
            param.push_back (to<int>(buf));

          // SGR mouse event (modes 1006 / 1016): CSI < Cb ; Cx ; Cy M/m
          if (prefix == '<' && !intermediate && (c == 'M' || c == 'm') && param.size() == 3) {
            DEBUG (MR::printf ("SGR mouse (%s): raw=0x%02x x=%d y=%d (%c)",
                  current_mouse_mode == MouseModeSGRPixel ? "pixel" : "cell",
                  param[0], param[1], param[2], c));
            if (c == 'm')
              param[0] = (param[0] & 0x1C) | 0x03;
            return callback (MouseEvent, param);
          }

          // DECRPM (DEC Report Mode): CSI ? mode ; status $ y
          if (prefix == '?' && intermediate == '$' && c == 'y')
            return callback (DECRPM, param);

          int event = CSImask | c;
          if (!prefix && !intermediate) {
            if (c >= 'A' && c <= 'D' && param.size() == 2 && (param[0] == 0 || param[0] == 1) && param[1] >= 2 && param[1] <= 16) {
              const int mod = param[1] - 1;
              if (mod & 0x01) event |= ShiftMask;
              if (mod & 0x02) event |= AltMask;
              if (mod & 0x04) event |= CtrlMask;
            }
            else if (c >= 'a' && c <= 'd' && param.empty()) {
              // rxvt/urxvt Shift+Arrow encoding: ESC [ a/b/c/d
              event = ShiftMask | CSImask | (c - 'a' + 'A');
            }
          }
          return callback (event, param);
        }
        c = next();
      }
      throw Exception ("unexpected input!");
    }


    bool EventLoop::OSC ()
    {
      throw Exception ("unexpected OSC sequence");
    }




    bool EventLoop::mouse ()
    {
      param.push_back (next()-0x20);
      param.push_back (next()-0x20);
      param.push_back (next()-0x20);

      DEBUG (MR::printf ("X10 mouse: raw=0x%02x x=%d y=%d", param[0], param[1], param[2]));

      return callback (MouseEvent, param);
    }



    void EventLoop::fill_buffer ()
    {
      current_char = 0;

#ifndef MRTRIX_WINDOWS
      struct pollfd pfd;
      pfd.fd = STDIN_FILENO;
      pfd.events = POLLIN;

      // if nothing on input stream, invoke idle event:
      poll (&pfd, 1, 0);
      if (!pfd.revents)
        callback (0, param);

      do {
        poll (&pfd, 1, -1);
        if (pfd.revents != POLLIN)
          throw Exception ("unexpected error on input stream");
        nread = read (STDIN_FILENO, buf, VT_READ_BUFSIZE);
        if (nread == -1 && errno != EAGAIN)
          throw Exception ("error reading user input");
      } while (nread == 0);
#endif
    }




  }
}



