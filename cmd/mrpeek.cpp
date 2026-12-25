#include "command.h"
#include "file/config.h"
#include "file/path.h"
#include "image.h"
#include "transform.h"
#include "algo/loop.h"
#include "interp/nearest.h"
#include "interp/linear.h"
#include "interp/cubic.h"
#include "filter/reslice.h"

#include "sixel.h"

using namespace MR;
using namespace App;
using namespace VT;

#define DEFAULT_PMIN 0.2
#define DEFAULT_PMAX 99.8

#define CROSSHAIR_COLOUR 1
#define STANDARD_COLOUR 2
#define HIGHLIGHT_COLOUR 3
#define STATIC_CMAP { {0,0,0}, { 50,50,0 }, {50,50,50}, {100,100,100} }

#define COLOURBAR_WIDTH 10
#define DEFAULT_TERMINAL_COLS 80
#define DEFAULT_CELL_WIDTH 8

vector<std::string> colourmap_choices_std;
vector<const char*> colourmap_choices_cstr;

enum ArrowMode { ARROW_SLICEVOL, ARROW_COLOUR, ARROW_CROSSHAIR, ARROW_OVERLAY_COLOUR, N_ARROW_MODES };
enum LogDisplayMode { LOG_OFF, LOG_LATEST, LOG_TAIL };


// commmand-line description and syntax:
// (used to produce the help page and verify validity of arguments at runtime)
void usage ()
{
  // lifted from cmd/mrcolour.cpp:
  const ColourMap::Entry* entry = ColourMap::maps;
  do {
    colourmap_choices_std.push_back (lowercase (entry->name));
    ++entry;
  } while (entry->name && !entry->special && !entry->is_colour);
  colourmap_choices_cstr.reserve (colourmap_choices_std.size() + 1);
  for (const auto& s : colourmap_choices_std)
    colourmap_choices_cstr.push_back (s.c_str());
  colourmap_choices_cstr.push_back (nullptr);



  AUTHOR = "Jianxiao Wu (vesaveronica@gmail.com) & "
    "Max Pietsch (maximilian.pietsch@kcl.ac.uk) & "
    "Daan Christiaens (daan.christiaens@kcl.ac.uk) & "
    "J-Donald Tournier (jdtournier@gmail.com)";

  SYNOPSIS = "preview images on the terminal (requires terminal with sixel support)";

  DESCRIPTION
#ifdef MRTRIX_WINDOWS
    + "NOTE: interactive mode is not currently supported on Windows."
#endif
    + "This requires a terminal capable of displaying sixel graphics (e.g. iTerm2 on macOS, "
    "minTTY on Windows, mlTerm on Linux). Displays the image specified within the terminal, "
    "and allows interacting with the image. Press the ? key while running for runtime usage "
    "instructions.";

  ARGUMENTS
  + Argument ("in", "the input image(s).").type_image_in ().allow_multiple();

  OPTIONS
#ifndef MRTRIX_WINDOWS
  + Option ("batch",
            "disables interactive mode")
#endif
  + Option ("sagittal",
            "view sagittal projection only. Default: orthoview")

  + Option ("coronal",
            "view coronal projection only. Default: orthoview")

  + Option ("axial",
            "view axial projection only. Default: orthoview")

  + Option ("plot",
            "specify plot dimension: "
            "0: L/R (sagittal); 1: A/P (coronal); 2 I/S (axial); 3 volumes... ")
  +   Argument ("number").type_integer(0)

  + Option ("range",
            "specify intensity range of the data. The image intensity will be scaled "
            "between the specified minimum and maximum intensity values. "
            "By default, percentile scaling is used. ")
  +   Argument ("min").type_float()
  +   Argument ("max").type_float()

  + Option ("percentile_range",
            "specify intensity range of the data. The image intensity will be scaled "
            "between the specified minimum and maximum percentile values. "
            "Defaults are: " + str(DEFAULT_PMIN, 3) + " - " + str(DEFAULT_PMAX, 3))
  +   Argument ("min").type_float()
  +   Argument ("max").type_float()

  + Option ("colourmap",
            "the colourmap to apply; choices are: " + join(colourmap_choices_std, ",") +
            ". Default is " + colourmap_choices_std[0] + ".")
  +   Argument ("name").type_choice (colourmap_choices_cstr.data())

  + Option ("focus",
            "set focus (crosshairs) at specified position, as a comma-separated "
            "list of values. Use empty entries to leave as default (e.g. '-focus ,,100' "
            "to place the focus on slice 100 along the z-axis, or '-focus ,,,4' to "
            "select volume 4).")
  +   Argument ("pos").type_sequence_float()

  + Option ("levels",
            "number of intensity levels in the colourmap. Default is 32.")
  +   Argument ("number").type_integer (2)

  + Option ("zoom",
            "scale the image size by the supplied factor")
    + Argument ("factor").type_float()

  + Option ("interpolation",
            "enable linear interpolation (default: nearest neighbour)")

  + Option ("notext",
            "omit text output to show only the sixel image")

  + Option ("nocrosshairs",
            "do not render crosshairs at the focus")

  + Option ("noimage",
            "do not render the main image")

  + OptionGroup ("Overlay options")

  + Option ("overlay.load",
            "load the specified image as an overlay").allow_multiple()
  +   Argument ("image").type_image_in()

  + Option ("overlay.colourmap",
            "the colourmap to apply to the overlay; choices are: " + join(colourmap_choices_std, ",") +
            ". Default is hot.").allow_multiple()
  +   Argument ("name").type_choice (colourmap_choices_cstr.data())

  + Option ("overlay.range",
            "specify intensity range of the overlay").allow_multiple()
  +   Argument ("min").type_float()
  +   Argument ("max").type_float()

  + Option ("overlay.threshold_min",
            "set the lower threshold value of the overlay").allow_multiple()
  +   Argument ("value").type_float()

  + Option ("overlay.threshold_max",
            "set the upper threshold value of the overlay").allow_multiple()
  +   Argument ("value").type_float()

  + Option ("overlay.no_threshold_min",
            "disable the lower threshold for the overlay").allow_multiple()

  + Option ("overlay.no_threshold_max",
            "disable the upper threshold for the overlay").allow_multiple()

  + Option ("overlay.levels",
            "number of intensity levels in the overlay colourmap. Default is 32.").allow_multiple()
  +   Argument ("number").type_integer (2)

  + Option ("overlay.interpolation",
            "enable or disable linear interpolation for the overlay").allow_multiple()
  +   Argument ("value").type_bool();
}


using value_type = float;
using ImageType = Image<value_type>;
using Reslicer = Adapter::Reslice<Interp::Nearest, ImageType>;
using LinearReslicer = Adapter::Reslice<Interp::Linear, ImageType>;
using CubicReslicer = Adapter::Reslice<Interp::Cubic, ImageType>;




struct ImageEntry {
  ImageType image;
  Sixel::ColourMaps colourmaps;
  vector<int> focus;
  int high_axis;

  ImageEntry (ImageType&& img, int cmap_ID, int num_levels) :
    image (std::move (img)),
    focus (3, 0),
    high_axis (image.ndim() > 4 ? 4 : -1)
  {
    colourmaps.add (STATIC_CMAP);
    colourmaps.add (cmap_ID, num_levels);
    for (int a = 0; a < 3; ++a)
      focus[a] = std::round (image.size(a) / 2.0);
  }
};

struct Overlay {
  ImageType image;
  Sixel::CMap cmap;
  value_type thresh_min;
  value_type thresh_max;
  bool visible;
  bool interpolate;

  Overlay (ImageType&& img, int cmap_ID, int num_levels, bool interp) :
    image (std::move (img)),
    cmap (cmap_ID, 0, num_levels),
    thresh_min (NaN),
    thresh_max (NaN),
    visible (true),
    interpolate (interp) { }

  bool passes_threshold (value_type val) const {
    if (!std::isfinite (val))
      return false;
    if (std::isfinite (thresh_min) && val < thresh_min)
      return false;
    if (std::isfinite (thresh_max) && val > thresh_max)
      return false;
    return true;
  }
};

// Global variables to hold slide dislay parameters:
// These will need to be moved into a struct/class eventually...
int levels = 32, default_colourmap_ID = 0, default_overlay_cmap_ID = 1;
int x_axis, y_axis, slice_axis = 2, plot_axis = slice_axis, high_axis = -1;
value_type pmin = DEFAULT_PMIN, pmax = DEFAULT_PMAX, zoom = 1.0, zoom_factor = 1.0;
bool crosshair = true, colorbar = true, orthoview = true, interactive = true;
bool do_plot = false, show_image = true, interpolate = false, show_text = true;
bool overlay_prefix = false;
vector<int> focus (3, 0);  // relative to original image grid
ArrowMode x_arrow_mode = ARROW_SLICEVOL, arrow_mode = x_arrow_mode;
LogDisplayMode log_mode = LOG_LATEST;
int last_image_width = 0, last_image_height = 0, last_plot_height = 0, last_display_rows = 0;
vector<ImageEntry> images;
size_t current_image_idx = 0;
vector<Overlay> overlays;
size_t active_overlay_idx = 0;
Sixel::ColourMaps plot_cmaps;

int find_colourmap_id (const std::string& name)
{
  const std::string lower = lowercase (name);
  for (size_t i = 0; i < colourmap_choices_std.size(); ++i)
    if (colourmap_choices_std[i] == lower)
      return int (i);
  return 0;
}


inline std::string move_down (int n) {
  if (interactive)
    return move_cursor (Down, n);
  std::string out;
  for (int i = 0; i < n; ++i)
    out += "\n";
  return out;
}


// calculate percentile of a list of numbers
// implementation based on `mrthreshold` - can be merged with Math::median in due course
template <class Container>
value_type percentile (Container& data, default_type percentile)
{
  // ignore nan
  auto isnotfinite = [](typename Container::value_type val) { return !std::isfinite(val); };
  data.erase (std::remove_if (data.begin(), data.end(), isnotfinite), data.end());
  if (percentile == 100.0) {
    return default_type(*std::max_element (data.begin(), data.end()));
  } else if (percentile == 0.0) {
    return default_type(*std::min_element (data.begin(), data.end()));
  } else {
    const default_type interp_index = 0.01 * percentile * (data.size()-1);
    const size_t lower_index = size_t(std::floor (interp_index));
    const default_type mu = interp_index - default_type(lower_index);
    std::nth_element (data.begin(), data.begin() + lower_index, data.end());
    const default_type lower_value = default_type(data[lower_index]);
    std::nth_element (data.begin(), data.begin() + lower_index + 1, data.end());
    const default_type upper_value = default_type(data[lower_index + 1]);
    return (1.0-mu)*lower_value + mu*upper_value;
  }
}





// Supporting functions for display
//
inline void set_axes ()
{
  switch (slice_axis) {
    case 0: x_axis = 1; y_axis = 2; break;
    case 1: x_axis = 0; y_axis = 2; break;
    case 2: x_axis = 0; y_axis = 1; break;
    default: throw Exception ("invalid axis specifier");
  }
}




inline std::string show_focus (ImageType& image)
{
  image.index(0) = focus[0];
  image.index(1) = focus[1];
  image.index(2) = focus[2];
  std::string out = ClearLine;
  out += "index: [ ";

  for (int d = 0; d < 3; d++) {
    if (d == x_axis) {
      if (arrow_mode == ARROW_CROSSHAIR)
        out += std::string(LeftRightArrow) + TextForegroundYellow;
      out += TextUnderscore;
    }
    else if (d == y_axis) {
      if (arrow_mode == ARROW_CROSSHAIR)
        out += std::string(UpDownArrow) + TextForegroundYellow;
      out += TextUnderscore;
    }
    else {
      if (arrow_mode == ARROW_SLICEVOL)
        out += std::string(LeftRightArrow) + TextForegroundYellow;
    }
    out += str(focus[d]) + TextReset + " ";
  }
  for (int n = 3; n < int(image.ndim()); ++n) {
    if (arrow_mode == ARROW_SLICEVOL) {
      if (n == 3)
        out += std::string(UpDownArrow) + TextForegroundYellow;
      else if (n == high_axis)
        out += std::string(DoubleLeftRightArrow) + TextForegroundCyan;
    }
    out += str(image.index(n)) + TextReset + " ";
  }
  out += "] ";

  out += "| value: " + str(image.value());

  return out;
}




inline Reslicer get_regridder (ImageType& image, int with_slice_axis)
{
  Header header_target (image);
  default_type original_extent;
  for (int d = 0; d < 3; ++d) {
    const float new_voxel_size = (d == with_slice_axis) ? image.spacing(d) : 1.0f/zoom;

    original_extent = image.size(d) * image.spacing(d);

    header_target.size(d) = std::round (image.size(d) * image.spacing(d) / new_voxel_size - 0.0001); // round down at .5
    for (size_t i = 0; i < 3; ++i)
      header_target.transform()(i,3) += 0.5 * (
          (new_voxel_size - header_target.spacing(d)) +
          (original_extent - (header_target.size(d) * new_voxel_size))
          ) * header_target.transform()(i,d);
    header_target.spacing(d) = new_voxel_size;
  }

  return { image, header_target };
}





void autoscale (ImageType& image, Sixel::CMap& cmap)
{
  auto image_regrid = get_regridder (image, slice_axis);
  const int x_dim = image_regrid.size(x_axis);
  const int y_dim = image_regrid.size(y_axis);
  image_regrid.index(slice_axis) = focus[slice_axis];

  vector<value_type> currentslice (x_dim*y_dim);
  size_t k = 0;
  std::cerr.flush();
  for (auto l = Loop (vector<size_t>({ size_t(x_axis), size_t(y_axis) }))(image_regrid); l; ++l) {
    //std::cerr << "[" << image_regrid.index(0) << " " << image_regrid.index(1) << " " << image_regrid.index(2) << "] ";
    currentslice[k++] = image_regrid.value();
  }

  value_type vmin = percentile(currentslice, pmin);
  value_type vmax = percentile(currentslice, pmax);
  cmap.set_scaling_min_max (vmin, vmax);
  INFO("reset intensity range to " + str(vmin) + " - " +str(vmax));
}






void autoscale_overlay (Overlay& ovl)
{
  const size_t nvox = size_t (ovl.image.size(0)) * size_t (ovl.image.size(1)) * size_t (ovl.image.size(2));
  const size_t step = std::max<size_t> (1, nvox / 200000);

  // Save current 3D indices (preserving axis 3+ volume indices):
  ssize_t saved[3] = { ovl.image.index(0), ovl.image.index(1), ovl.image.index(2) };

  vector<value_type> passing;
  vector<value_type> all_finite;
  size_t idx = 0;
  for (auto l = Loop (0, 3) (ovl.image); l; ++l, ++idx) {
    if (idx % step != 0)
      continue;
    const value_type val = ovl.image.value();
    if (std::isfinite (val)) {
      all_finite.push_back (val);
      if (ovl.passes_threshold (val))
        passing.push_back (val);
    }
  }
  for (int d = 0; d < 3; ++d)
    ovl.image.index(d) = saved[d];

  vector<value_type>& samples = passing.size() ? passing : all_finite;
  if (samples.empty()) {
    ovl.cmap.set_scaling_min_max (0.0f, 1.0f);
    return;
  }

  value_type vmin = percentile (samples, pmin);
  value_type vmax = percentile (samples, pmax);
  if (vmax <= vmin) {
    auto mm = std::minmax_element (samples.begin(), samples.end());
    vmin = *mm.first;
    vmax = *mm.second;
  }
  if (vmax <= vmin) {
    vmin = (vmin > 0.0f) ? 0.0f : vmin - 0.5f;
    vmax = (vmax > vmin) ? vmax : vmin + 1.0f;
  }
  ovl.cmap.set_scaling_min_max (vmin, vmax);
  INFO ("reset overlay \"" + Path::basename (ovl.image.name()) + "\" intensity range to " + str(vmin) + " - " + str(vmax));
}






Sixel::ColourMaps build_frame_cmaps (const Sixel::CMap& main_cmap, vector<int>& ovl_cmap_idx)
{
  ovl_cmap_idx.assign (overlays.size(), -1);

  // STATIC_CMAP occupies indices 0..4 (next_index = 5), leaving 251 registers (5..255):
  constexpr int max_avail = 251;
  int total_req = main_cmap.levels() + 1;
  int n_vis = 0;
  for (const auto& ovl : overlays) {
    if (ovl.visible) {
      total_req += ovl.cmap.levels() + 1;
      ++n_vis;
    }
  }

  const float scale = (total_req > max_avail && total_req > (1 + n_vis))
    ? float (max_avail - (1 + n_vis)) / float (total_req - (1 + n_vis))
    : 1.0f;

  Sixel::ColourMaps frame_cmaps;
  frame_cmaps.add (STATIC_CMAP);

  auto add_capped = [&] (Sixel::CMap c) -> int {
    if (scale < 1.0f)
      c.set_levels (std::max (2, int (std::floor (c.levels() * scale))));
    const int remaining = 255 - (frame_cmaps.maximum() + 1);
    if (remaining < 1)
      return -1;
    if (c.levels() > remaining)
      c.set_levels (remaining);
    const int pos = frame_cmaps.size();
    frame_cmaps.add (c);
    return pos;
  };

  add_capped (main_cmap);
  for (size_t i = 0; i < overlays.size(); ++i) {
    if (overlays[i].visible)
      ovl_cmap_idx[i] = add_capped (overlays[i].cmap);
  }
  return frame_cmaps;
}






template <class InterpType>
void render_overlay_slice (InterpType& ovl_regrid, const Overlay& ovl, const Sixel::ViewPort& view, const Sixel::CMap& cmap)
{
  const int x_dim = ovl_regrid.size (x_axis);
  const int y_dim = ovl_regrid.size (y_axis);

  ovl_regrid.index (slice_axis) = focus[slice_axis];
  for (int y = 0; y < y_dim; ++y) {
    ovl_regrid.index (y_axis) = y_dim - 1 - y;
    for (int x = 0; x < x_dim; ++x) {
      ovl_regrid.index (x_axis) = x_dim - 1 - x;
      const value_type val = ovl_regrid.value();
      if (ovl.passes_threshold (val))
        view (x, y) = cmap (val);
    }
  }
}






void display_overlays (Reslicer& regrid, const Sixel::ViewPort& view, const Sixel::ColourMaps& cmaps, const vector<int>& ovl_cmap_idx)
{
  static const vector<uint32_t> no_oversample = { 1, 1, 1 };
  for (size_t i = 0; i < overlays.size(); ++i) {
    if (ovl_cmap_idx[i] < 0)
      continue;
    auto& ovl = overlays[i];
    const auto& cmap = cmaps[ovl_cmap_idx[i]];
    if (ovl.interpolate) {
      Adapter::Reslice<Interp::Linear, ImageType> ovl_regrid (ovl.image, regrid, Adapter::NoTransform, no_oversample, NaN);
      render_overlay_slice (ovl_regrid, ovl, view, cmap);
    }
    else {
      Adapter::Reslice<Interp::Nearest, ImageType> ovl_regrid (ovl.image, regrid, Adapter::NoTransform, no_oversample, NaN);
      render_overlay_slice (ovl_regrid, ovl, view, cmap);
    }
  }
}






value_type sample_overlay_at_focus (const ImageType& main_img, Overlay& ovl)
{
  const Eigen::Vector3d scanner = Transform (main_img).voxel2scanner * Eigen::Vector3d (focus[0], focus[1], focus[2]);
  if (ovl.interpolate) {
    Interp::Linear<ImageType> interp (ovl.image, NaN);
    if (interp.scanner (scanner))
      return interp.value();
  }
  else {
    Interp::Nearest<ImageType> interp (ovl.image, NaN);
    if (interp.scanner (scanner))
      return interp.value();
  }
  return NaN;
}






std::string show_overlay_status (const ImageType& main_img)
{
  if (overlays.empty())
    return "";
  auto& ovl = overlays[active_overlay_idx];
  const value_type val = sample_overlay_at_focus (main_img, ovl);

  std::string out = ClearLine;
  out += "overlay";
  if (overlays.size() > 1)
    out += " [" + str (active_overlay_idx + 1) + "/" + str (overlays.size()) + "]";
  out += ": " + Path::basename (ovl.image.name());
  if (!ovl.visible)
    out += " (hidden)";
  if (ovl.image.ndim() > 3)
    out += " | vol: " + str (ovl.image.index (3));
  out += " | val: " + (std::isfinite (val) ? str (val, 4) : std::string ("-"));
  out += " | range: ";
  if (arrow_mode == ARROW_OVERLAY_COLOUR)
    out += TextForegroundYellow;
  if (ovl.cmap.scaling_set())
    out += "[" + str (ovl.cmap.min(), 4) + ", " + str (ovl.cmap.max(), 4) + "]";
  else
    out += "auto";
  out += TextReset;
  if (std::isfinite (ovl.thresh_min) || std::isfinite (ovl.thresh_max)) {
    out += " | thresh: ["
      + (std::isfinite (ovl.thresh_min) ? str (ovl.thresh_min, 4) : std::string ("-"))
      + ", "
      + (std::isfinite (ovl.thresh_max) ? str (ovl.thresh_max, 4) : std::string ("-"))
      + "]";
  }
  return out;
}






// add crosshairs at the specified position,
// using colour index specified:
void draw_frame (const Sixel::ViewPort& view, int index)
{
  for (int x = 0; x < view.xdim(); ++x)
    view(x,0) = view(x,view.ydim()-1) = index;
  for (int y = 0; y < view.ydim(); ++y)
    view(0,y) = view(view.xdim()-1,y) = index;
}






// add crosshairs at the specified position,
// using colour index specified:
void draw_crosshairs (const Sixel::ViewPort& view, int x0, int y0, int index) {
  for (int x = 0; x < view.xdim(); ++x)
    view(x,y0) = index;
  for (int y = 0; y < view.ydim(); ++y)
    view(x0,y) = index;
}




template <class InterpType>
void render_slice (InterpType& regrid, const Sixel::ViewPort& view, const Sixel::CMap& cmap)
{
  const int x_dim = regrid.size(x_axis);
  const int y_dim = regrid.size(y_axis);

  regrid.index(slice_axis) = focus[slice_axis];
  for (int y = 0; y < y_dim; ++y) {
    regrid.index(y_axis) = y_dim-1-y;
    for (int x = 0; x < x_dim; ++x) {
      regrid.index(x_axis) = x_dim-1-x;
      view(x,y) = cmap (regrid.value());
    }
  }
}



void display_slice (ImageType& image, Reslicer& regrid, const Sixel::ViewPort& view, const Sixel::CMap& cmap)
{
  if (interpolate) {
    LinearReslicer reslicer (image, regrid);
    render_slice (reslicer, view, cmap);
  }
  else
    render_slice (regrid, view, cmap);
}



void draw_colourbar (const Sixel::ViewPort& view, const Sixel::CMap& cmap)
{
  for (int y = 0; y < view.ydim(); ++y) {
    int colour = cmap.index + std::round (cmap.levels() * (1.0f-float (y)/view.ydim()));
    for (int x = 0; x < view.xdim(); ++x)
      view (x,y) = colour;
  }
}






std::string plot (ImageType& image, int plot_axis)
{
  set_axes();

  const int radius = std::max<int>(1, std::round(zoom));
  const int pad = std::max(radius, std::max<int>(2, std::round(2*zoom)));
  const int x_dim = std::max(100.0, 2.0f * std::max(std::max (image.size(0)*image.spacing(0), image.size(1)*image.spacing(1)), image.size(2)*image.spacing(2)) * zoom) + 2 * pad;
  const int y_dim = std::round((float) x_dim / 1.618033) + 2 * pad;
  last_plot_height = y_dim;

  for (int n = 0; n < 3; ++n)
    image.index(n) = focus[n];

  ssize_t current_index = image.index (plot_axis);
  image.index(plot_axis) = 0;

  std::vector<value_type> plotslice (image.size(plot_axis));
  std::vector<value_type> plotslice_finite (image.size(plot_axis));
  size_t k = 0;
  for (auto l = Loop (plot_axis)(image); l; ++l) {
    plotslice[k] = image.value();
    plotslice_finite[k] = plotslice[k];
    ++k;
  }
  value_type vmin = percentile(plotslice_finite, 0); // non-finite values removed
  value_type vmax = percentile(plotslice_finite, 100);
  if (vmax == vmin) {
    vmin -= 1e-3;
    vmax += 1e-3;
  }

  if (!plot_cmaps.size())
    plot_cmaps.add (STATIC_CMAP);

  Sixel::Encoder encoder (x_dim, y_dim, plot_cmaps);
  auto canvas = encoder.viewport();

  int last_x, last_y;
  bool connect_dots = false;
  const int x_offset = pad, y_offset = y_dim-1-pad;
  // coordinate axes
  for (int x = 0; x < x_dim; ++x)
    canvas(x, y_offset) = HIGHLIGHT_COLOUR;
  for (int y = 0; y < y_dim; ++y)
    canvas(x_offset, y) = HIGHLIGHT_COLOUR;
  for (int index = 0; index < int(plotslice.size()); ++index) {
    int x = std::round(float(index) / (plotslice.size() - 1) * (x_dim - 2 * pad));
    assert(x < x_dim);
    assert(x >= 0);
    int r0 = (index % 10) == 0 ? -pad : -std::max(1, pad/2);
    for (int y = r0; y < 0; ++y)
      canvas(x_offset + x, y_offset - y) = HIGHLIGHT_COLOUR;
  }

  for (int index = 0; index < int(plotslice.size()); ++index) {
    // ignore non-finite point, don't connect neighbouring data
    if (!std::isfinite(plotslice[index])) {
      connect_dots = false;
      continue;
    }
    int x = std::round(float(index) / (plotslice.size() - 1) * (x_dim - 2 * pad));
    int y = std::round(float(plotslice[index] - vmin) / (vmax - vmin) * (y_dim - 2 * pad));
    assert(x < x_dim);
    assert(x >= 0);
    assert(y < y_dim);
    assert(y >= 0);

    if (crosshair && ((plot_axis < 3 && index == focus[plot_axis]) || (plot_axis > 2 && index == current_index))) {
      // focus position: draw line
      for (int r = 0; r < y_offset; ++r)
        canvas (x_offset+x, r) = CROSSHAIR_COLOUR;
    }

    // plot line segment
    if (connect_dots) {
      assert(x > last_x);
      const int delta_x = x - last_x;
      const int delta_y = y - last_y;
      for (int dx = 0; dx <= delta_x; ++dx) {
        int dy1 = (dx > 0 ) ? std::round (delta_y*(dx-0.5f)/float(delta_x)) : 0;
        int dy2 = (dx < delta_x) ? std::round (delta_y*(dx+0.5f)/float(delta_x)) : delta_y;
        if (dy1 > dy2)
          std::swap (dy1, dy2);
        for (int ypos = dy1; ypos <= dy2; ++ypos)
          canvas (x_offset + last_x + dx, y_offset - (last_y + ypos)) = STANDARD_COLOUR;
      }
    }

    // data: draw +
    for (int r = -radius; r <= radius; ++r)
      canvas(x_offset + x, y_offset - (y+r)) = HIGHLIGHT_COLOUR;
    for (int r = -radius; r <= radius; ++r)
      canvas(x_offset + (x + r), y_offset - y) = HIGHLIGHT_COLOUR;

    connect_dots = true;
    last_x = x; last_y = y;
  }

  image.index (plot_axis) = current_index;

  // encode buffer and print out:
  std::string out = move_down (2);
  if (show_text) out += CarriageReturn + str(vmax) + move_down(1) + CarriageReturn;
  out += encoder.write();
  if (show_text) out += ClearLine + str(vmin)
    + move_down(1) + CarriageReturn + ClearLine
    + "plot axis: " + str(plot_axis) + " | x range: [ 0 " + str(plotslice.size() - 1) + " ]";

  return out;
}








struct PanelRect {
  int slice_axis;
  int x_axis, y_axis;
  int x0, y0;        // panel bounding box in sixel canvas pixels
  int width, height;
  int img_y0;        // top of slice image inside panel (y0 + dy)
  int x_dim, y_dim;  // slice image dimensions in sixel pixels
};
vector<PanelRect> panels;

std::string display_image (ImageType& image, const Sixel::ColourMaps& cmaps, const vector<int>& ovl_cmap_idx, int colourbar_offset)
{
  const auto& cmap = cmaps[1];
  const int active_ovl_cmap = (!overlays.empty() && active_overlay_idx < ovl_cmap_idx.size())
    ? ovl_cmap_idx[active_overlay_idx] : -1;
  const int right_cbar_offset = (colorbar && active_ovl_cmap >= 0) ? 2 * COLOURBAR_WIDTH : 0;

  std::string out;
  panels.clear();
  if (orthoview) {
    const int backup_slice_axis = slice_axis;

    Reslicer regrid[3] = {
      get_regridder (image, 0),
      get_regridder (image, 1),
      get_regridder (image, 2)
    };

    // set up canvas:
    const int panel_y_dim = std::max(regrid[0].size(2), regrid[2].size(1));
    const int img_total_x = regrid[0].size(1) + regrid[1].size(0) + regrid[2].size(0);
    last_image_width = colourbar_offset + img_total_x + right_cbar_offset;
    last_image_height = panel_y_dim;
    Sixel::Encoder encoder (last_image_width, panel_y_dim, cmaps);

    if (colorbar) draw_colourbar (encoder.viewport (0, 0, COLOURBAR_WIDTH), cmap);
    if (right_cbar_offset)
      draw_colourbar (encoder.viewport (colourbar_offset + img_total_x + COLOURBAR_WIDTH, 0, COLOURBAR_WIDTH),
          cmaps[active_ovl_cmap]);


    int x_pos = colourbar_offset;
    for (slice_axis = 0; slice_axis < 3; ++slice_axis) {
      set_axes();
      const int x_dim = regrid[slice_axis].size (x_axis);
      const int y_dim = regrid[slice_axis].size (y_axis);
      // recentring
      const int dy = (panel_y_dim - y_dim) / 2;
      panels.push_back ({ slice_axis, x_axis, y_axis, x_pos, 0, x_dim, panel_y_dim, dy, x_dim, y_dim });
      auto view = encoder.viewport (x_pos, 0, regrid[slice_axis].size (x_axis), panel_y_dim);
      auto slice_view = view.viewport (0, dy);
      display_slice (image, regrid[slice_axis], slice_view, cmap);
      display_overlays (regrid[slice_axis], slice_view, cmaps, ovl_cmap_idx);

      if (crosshair) {
        int x = std::round(x_dim - image.spacing(x_axis) * (focus[x_axis] + 0.5) * zoom);
        int y = std::round(y_dim - image.spacing(y_axis) * (focus[y_axis] + 0.5) * zoom);
        x = std::max (std::min (x, x_dim-1), 0);
        y = std::max (std::min (y, y_dim-1), 0);
        draw_crosshairs (view, x, y+dy, CROSSHAIR_COLOUR);
      }

      if (interactive && slice_axis == backup_slice_axis)
        draw_frame (view, HIGHLIGHT_COLOUR);

      x_pos += regrid[slice_axis].size (x_axis);
    }
    slice_axis = backup_slice_axis;
    set_axes();

    // encode buffer and print out:
    out += encoder.write();
  }
  else {
    auto regrid = get_regridder (image, slice_axis);
    const int x_dim = regrid.size (x_axis);
    const int y_dim = regrid.size (y_axis);
    last_image_width = colourbar_offset + x_dim + right_cbar_offset;
    last_image_height = y_dim;

    panels.push_back ({ slice_axis, x_axis, y_axis, colourbar_offset, 0, x_dim, y_dim, 0, x_dim, y_dim });

    Sixel::Encoder encoder (last_image_width, y_dim, cmaps);
    if (colorbar) draw_colourbar (encoder.viewport (0, 0, COLOURBAR_WIDTH), cmap);
    if (right_cbar_offset)
      draw_colourbar (encoder.viewport (colourbar_offset + x_dim + COLOURBAR_WIDTH, 0, COLOURBAR_WIDTH),
          cmaps[active_ovl_cmap]);

    auto view = encoder.viewport(colourbar_offset, 0, x_dim, y_dim);
    display_slice (image, regrid, view, cmap);
    display_overlays (regrid, view, cmaps, ovl_cmap_idx);

    if (crosshair) {
      int x = std::round(x_dim - image.spacing(x_axis) * (focus[x_axis] + 0.5) * zoom);
      int y = std::round(y_dim - image.spacing(y_axis) * (focus[y_axis] + 0.5) * zoom);
      x = std::max (std::min (x, x_dim-1), 0);
      y = std::max (std::min (y, y_dim-1), 0);
      draw_crosshairs (view, x, y, CROSSHAIR_COLOUR);
    }

    //view.draw_colourbar ();

    // encode buffer and print out:
    out += encoder.write();
  }
  return out;
}






// Show the main image,
// run repeatedly to update display.
std::string display (ImageType& image, Sixel::ColourMaps& colourmaps)
{
  std::string out;
  auto& cmap = colourmaps[1];

  if (show_image) {
    set_axes();
    for (int n = 0; n < 3; ++n) {
      if (focus[n] < 0) focus[n] = 0;
      if (focus[n] >= image.size(n)) focus[n] = image.size(n)-1;
    }

    if (!cmap.scaling_set())
      autoscale (image, cmap);
    for (auto& ovl : overlays)
      if (ovl.visible && !ovl.cmap.scaling_set())
        autoscale_overlay (ovl);

    vector<int> ovl_cmap_idx;
    auto frame_cmaps = build_frame_cmaps (cmap, ovl_cmap_idx);
    const std::string img_str = display_image (image, frame_cmaps, ovl_cmap_idx, 2*COLOURBAR_WIDTH);

    const bool show_ovl_cbar_labels = show_text && colorbar && !overlays.empty()
      && active_overlay_idx < ovl_cmap_idx.size() && ovl_cmap_idx[active_overlay_idx] >= 0;

    int ovl_col_end = 0;
    std::string ovl_max_str, ovl_min_str;
    if (show_ovl_cbar_labels) {
      const auto& ovl_cmap = overlays[active_overlay_idx].cmap;
      ovl_max_str = str (ovl_cmap.max(), 4);
      ovl_min_str = str (ovl_cmap.min(), 4);
      const int cw = cell_width() > 0 ? cell_width() : DEFAULT_CELL_WIDTH;
      const int right_px = cw + last_image_width; // col 2 offset (1*cw) + canvas width
      ovl_col_end = (right_px + cw - 1) / cw;
      const int cols = interactive ? term_cols() : 0;
      if (cols > 1 && ovl_col_end > cols - 1)
        ovl_col_end = cols - 1;
    }

    if (show_text) {
      out += ClearLine;
      const std::string max_str = str (cmap.max(), 4);
      if (arrow_mode == ARROW_COLOUR)
        out += TextForegroundYellow;
      out += max_str + TextReset;

      std::string title;
      if (images.size() > 1)
        title = "[" + str (current_image_idx + 1) + "/" + str (images.size()) + "] ";
      title += Path::basename (image.name());

      const int cols = interactive ? term_cols() : 0;
      int max_title_end = cols > 1 ? cols - 1 : 0;
      int ovl_max_col = 0;
      if (show_ovl_cbar_labels) {
        ovl_max_col = std::max (int (max_str.size()) + 3, ovl_col_end - int (ovl_max_str.size()) + 1);
        max_title_end = (max_title_end > 0) ? std::min (max_title_end, ovl_max_col - 3) : (ovl_max_col - 3);
      }

      const int title_start = int (max_str.size()) + 4; // 1-based col after max_str + "   "
      if (max_title_end > 0) {
        const int avail = max_title_end - title_start + 1;
        if (avail <= 0)
          title.clear();
        else if (int (title.size()) > avail)
          title = (avail > 3) ? (title.substr (0, avail - 3) + "...") : title.substr (0, avail);
      }
      int cur_col = int (max_str.size()) + 1;
      if (!title.empty()) {
        out += "   " + title;
        cur_col += 3 + int (title.size());
      }

      if (show_ovl_cbar_labels) {
        if (interactive)
          out += position_cursor_at_col (ovl_max_col);
        else
          out += std::string (std::max (1, ovl_max_col - cur_col), ' ');
        if (arrow_mode == ARROW_OVERLAY_COLOUR)
          out += TextForegroundYellow;
        out += ovl_max_str + TextReset;
      }

      out += move_down(1) + position_cursor_at_col (2);
    }

    out += img_str + CarriageReturn + ClearLine;

    if (show_text) {
      const std::string min_str = str (cmap.min(), 4);
      if (arrow_mode == ARROW_COLOUR)
        out += TextForegroundYellow;
      out += min_str + TextReset;

      if (show_ovl_cbar_labels) {
        const int ovl_min_col = std::max (int (min_str.size()) + 2, ovl_col_end - int (ovl_min_str.size()) + 1);
        if (interactive)
          out += position_cursor_at_col (ovl_min_col);
        else
          out += std::string (std::max (1, ovl_min_col - int (min_str.size()) - 1), ' ');
        if (arrow_mode == ARROW_OVERLAY_COLOUR)
          out += TextForegroundYellow;
        out += ovl_min_str + TextReset;
      }

      out += move_down(1) + CarriageReturn;
    }
  }
  else {
    panels.clear();
    last_image_width = 0;
    last_image_height = 0;
  }


  if (show_text) out += show_focus(image);

  if (interactive && orthoview && show_text) {
    out += " | active: ";
    switch (slice_axis) {
      case (0): out += std::string (TextUnderscore) + "s" + TextReset + "agittal"; break;
      case (1): out += std::string (TextUnderscore) + "c" + TextReset + "oronal"; break;
      case (2): out += std::string (TextUnderscore) + "a" + TextReset + "xial"; break;
      default: break;
    };
  }

  if (interactive && show_text)
    out += std::string(" | help: ") + TextUnderscore + "?" + TextReset;
  if (show_text && !overlays.empty())
    out += move_down (1) + CarriageReturn + show_overlay_status (image);
  if (interactive && overlay_prefix) {
    out += move_down (1) + CarriageReturn + ClearLine + std::string (TextForegroundCyan)
      + "overlay: [o]pen [w]close [v]is [Tab]next [1-9]cmap [r]ange [b]right [t/T]thresh [i]nterp [l]evels [a]uto [[/]]vol [Esc]"
      + TextReset;
  }
  if (do_plot)
    out += plot (image, plot_axis);

  if (interactive) {
    const int ch = cell_height() > 0 ? cell_height() : 16;
    int used_rows = 0;
    if (show_image) {
      if (show_text) used_rows += 2;
      used_rows += (last_image_height + ch - 1) / ch + 1;
    }
    if (show_text) used_rows += 1;
    if (show_text && !overlays.empty()) used_rows += 1;
    if (overlay_prefix) used_rows += 1;
    if (do_plot)
      used_rows += 2 + (show_text ? 2 : 0) + (last_plot_height + ch - 1) / ch + 1;

    size_t n_log_lines = 0;
    const auto& logs = log_messages();
    if (log_mode != LOG_OFF && !logs.empty()) {
      const int rows = term_rows();
      const int cols = term_cols();
      const int max_cols = cols > 1 ? cols - 1 : 0;
      const int avail_rows = rows > 0 ? std::max (0, rows - used_rows) : 5;
      const int max_lines = (log_mode == LOG_TAIL) ? std::min (10, avail_rows) : std::min (1, avail_rows);

      if (max_lines > 0) {
        n_log_lines = std::min<size_t> (max_lines, logs.size());
        const size_t start = logs.size() - n_log_lines;
        for (size_t i = start; i < logs.size(); ++i) {
          std::string line = format_log_entry (logs[i], max_cols);
          if (log_mode == LOG_LATEST && logs.size() > 1) {
            const std::string suffix = " (" + str(logs.size()) + " msgs, L: log)";
            line = format_log_entry (logs[i], max_cols > int(suffix.size()) ? max_cols - int(suffix.size()) : max_cols) + suffix;
          }
          out += move_down (1) + CarriageReturn + ClearLine + line;
        }
      }
    }
    last_display_rows = used_rows + int (n_log_lines);
    out += ClearToEndOfScreen;
  }

  return out;
}














void show_help ()
{
  auto key = [](const char* left, const char* right) {
    return move_cursor(Down,1) + position_cursor_at_col (3) + left
      + position_cursor_at_col (26) + right;
  };

  std::string out = ClearScreen;
  out += CursorHome
    + key ("mrpeek key bindings:", "")
    + move_cursor(Down,1)
    + key ("up/down", "previous/next slice")
    + key ("left/right", "previous/next volume (axis 3)")
    + key ("Shift+left/right, [/]", "previous/next higher dimension (axis 4+)")
    + key ("g / G", "go to volume (axis 3) / higher dimension (axis 4+)")
    + key ("a / s / c", "axial / sagittal / coronal projection")
    + key ("v", "toggle orthoview")
    + key ("m", "toggle image display")
    + key ("t", "toggle text overlay")
    + key ("d", "choose higher dimension (axis 4+)")
    + key ("- / +", "zoom out / in")
    + key ("x / <space>", "toggle arrow key crosshairs control")
    + key ("b", "toggle arrow key brightness control")
    + key ("f", "show / hide crosshairs")
    + key ("r", "reset focus")
    + key ("i", "toggle between nearest (default) and linear interpolation")
    + key ("left mouse & drag", "move focus")
    + key ("right mouse & drag", "adjust brightness / contrast")
    + key ("Esc", "reset brightness / contrast")
    + key ("1-9", "select colourmap")
    + key ("l", "select number of colourmap levels")
    + key ("L", "toggle log / debug message display")
    + key ("p", "intensity plot along specified axis")
    + key ("Tab / Shift+Tab", "next / previous image")
    + key ("Ctrl-O / Ctrl-W", "open / close image")
    + key ("o <key>", "overlay prefix: o=open, w=close, v=vis, Tab=next, 1-9=cmap,")
    + key ("", "  r=range, b=brightness, t/T=min/max thresh, i=interp, l=levels, a=auto, [/]=vol")
    + move_cursor(Down,1)
    + key ("q / Q / Crtl-C", "exit mrpeek")
    + move_cursor(Down,1)
    + key ("press any key to exit help page", "");

  std::cout << out;
  std::cout.flush();

  struct CallBack : public EventLoop::CallBack
  {
    bool operator() (int event, const std::vector<int>& param) override { return event == 0; }
  } callback;
  EventLoop (callback).run();

  std::cout << ClearScreen;
}






bool query_int (const std::string& prompt,
    int& value,
    int vmin = std::numeric_limits<int>::min(),
    int vmax = std::numeric_limits<int>::max())
{
  std::cout << CarriageReturn << ClearLine << prompt;
  std::cout.flush();

  struct CallBack : public EventLoop::CallBack
  {
    CallBack (int vmin, int vmax) : vmin (vmin), vmax (vmax) { }
    bool operator() (int event, const std::vector<int>& param) override
    {
      if (event == CarriageReturn)
        return false;
      if (event == Escape) {
        response.clear();
        return false;
      }
      if (event >= '0' && event <= '9') {
        response += char(event);
        std::cout << char(event);
        std::cout.flush();
      }
      else if (event == Backspace) {
        if (response.size()) {
          response.pop_back();
          std::cout << move_cursor (Left, 1) << ClearLineFromCursorRight;
          std::cout.flush();
        }
      }
      return true;
    }

    bool get_value (int& value) {
      if (response.size()) {
        value = to<int> (response);
        return (value >= vmin && value <= vmax);
      }
      return false;
    }

    int vmin, vmax;
    std::string response;
  } callback (vmin, vmax);
  EventLoop (callback).run();

  return callback.get_value (value);
}






bool query_string (const std::string& prompt, std::string& value, bool complete_path = false, bool allow_empty = false)
{
  std::cout << CursorOn << CarriageReturn << ClearLine << prompt << ClearToEndOfScreen;
  std::cout.flush();

  struct CallBack : public EventLoop::CallBack
  {
    CallBack (const std::string& prompt, bool complete_path) :
      prompt (prompt), complete_path (complete_path), cancelled (false),
      last_was_tab (false), showing_completions (false) { }

    void redraw () {
      std::cout << CarriageReturn << ClearLine << prompt << response << ClearToEndOfScreen;
      std::cout.flush();
      showing_completions = false;
    }

    void show_completions (const vector<std::string>& display_names, const vector<bool>& is_dirs) {
      const int rows = term_rows();
      const int cols = term_cols();
      const int max_cols = cols > 1 ? cols - 1 : 79;
      const int avail_below = rows > 0 ? std::max (0, rows - last_display_rows) : 6;

      std::string out = SaveCursor;
      if (display_names.empty()) {
        if (avail_below >= 1)
          out += move_down (1) + CarriageReturn + ClearLine + std::string (TextForegroundYellow) + "(no matches)" + TextReset + ClearToEndOfScreen;
        else {
          const std::string hint = "  (no matches)";
          if (int (prompt.size() + response.size() + hint.size()) <= max_cols)
            out += std::string (TextForegroundYellow) + hint + TextReset;
        }
      }
      else if (avail_below >= 1) {
        const int max_rows = std::min (avail_below, 8);
        size_t max_len = 0;
        for (const auto& s : display_names)
          max_len = std::max (max_len, s.size());
        const int col_w = std::min (max_cols, int (max_len) + 2);
        const int n_cols = std::max (1, max_cols / col_w);
        const size_t total_slots = size_t (max_rows) * size_t (n_cols);
        const bool truncated = display_names.size() > total_slots;
        const size_t n_show = truncated ? (total_slots > 0 ? total_slots - 1 : 0) : display_names.size();
        const int n_rows = std::min (max_rows, int ((display_names.size() + n_cols - 1) / n_cols));

        for (int r = 0; r < n_rows; ++r) {
          out += move_down (1) + CarriageReturn + ClearLine;
          int line_len = 0;
          for (int c = 0; c < n_cols; ++c) {
            const size_t idx = size_t (r) * size_t (n_cols) + size_t (c);
            if (idx >= display_names.size())
              break;
            if (truncated && idx == n_show) {
              const std::string more = "... (+" + str (display_names.size() - n_show) + " more)";
              const int rem = max_cols - line_len;
              if (rem > 0)
                out += std::string (TextForegroundYellow) + more.substr (0, rem) + TextReset;
              break;
            }
            std::string item = display_names[idx];
            if (int (item.size()) > col_w - 1 && col_w > 4)
              item = item.substr (0, col_w - 4) + "...";
            const int pad = (c + 1 < n_cols) ? std::max (1, col_w - int (item.size())) : 0;
            if (line_len + int (item.size()) > max_cols)
              break;
            if (is_dirs[idx])
              out += std::string (TextForegroundCyan) + item + TextReset;
            else
              out += item;
            line_len += int (item.size());
            if (pad > 0 && line_len + pad <= max_cols) {
              out += std::string (pad, ' ');
              line_len += pad;
            }
          }
        }
        out += ClearToEndOfScreen;
      }
      else {
        // Prompt is on the bottom row: show compact inline preview after cursor
        const int rem = max_cols - int (prompt.size() + response.size());
        if (rem > 6) {
          std::string hint = "  [";
          size_t shown = 0;
          for (size_t i = 0; i < display_names.size(); ++i) {
            const std::string sep = shown ? " " : "";
            if (int (hint.size() + sep.size() + display_names[i].size() + 12) > rem) {
              hint += " +" + str (display_names.size() - shown);
              break;
            }
            hint += sep + display_names[i];
            ++shown;
          }
          hint += "]";
          out += std::string (TextForegroundYellow) + hint.substr (0, rem) + TextReset;
        }
      }
      out += RestoreCursor;
      std::cout << out;
      std::cout.flush();
      showing_completions = true;
    }

    void do_tab_complete () {
      if (!complete_path)
        return;
      std::string expanded = response;
      bool tilde = false;
      if (expanded == "~" || (expanded.size() >= 2 && expanded[0] == '~' && expanded[1] == '/')) {
        try {
          expanded = Path::home() + expanded.substr (1);
          tilde = true;
        } catch (...) { return; }
      }
      const std::string dir = Path::dirname (expanded);
      const std::string prefix = Path::basename (expanded);
      vector<std::string> matches;
      try {
        Path::Dir d (dir);
        std::string entry;
        while ((entry = d.read_name()).size()) {
          if (prefix.empty() && !entry.empty() && entry[0] == '.')
            continue;
          if (entry.compare (0, prefix.size(), prefix) == 0)
            matches.push_back (entry);
        }
      } catch (...) { return; }

      if (matches.empty()) {
        show_completions ({}, {});
        last_was_tab = false;
        return;
      }

      std::sort (matches.begin(), matches.end());

      std::string common = matches[0];
      for (size_t i = 1; i < matches.size(); ++i) {
        size_t k = 0;
        while (k < common.size() && k < matches[i].size() && common[k] == matches[i][k])
          ++k;
        common.resize (k);
      }

      std::string completed = dir.empty() ? common : Path::join (dir, common);
      if (matches.size() == 1) {
        try {
          if (Path::is_dir (completed) && (completed.empty() || completed.back() != '/'))
            completed += '/';
        } catch (...) { }
      }
      if (tilde) {
        const std::string h = Path::home();
        if (completed.compare (0, h.size(), h) == 0)
          completed = "~" + completed.substr (h.size());
      }

      const bool changed = (completed != response);
      response = completed;
      if (changed || matches.size() == 1)
        redraw();

      if (matches.size() == 1) {
        last_was_tab = false;
        return;
      }

      if (last_was_tab) {
        vector<std::string> display_names;
        vector<bool> is_dirs;
        display_names.reserve (matches.size());
        is_dirs.reserve (matches.size());
        for (const auto& m : matches) {
          const std::string full = dir.empty() ? m : Path::join (dir, m);
          bool is_d = false;
          try { is_d = Path::is_dir (full); } catch (...) { }
          display_names.push_back (is_d ? (m + "/") : m);
          is_dirs.push_back (is_d);
        }
        show_completions (display_names, is_dirs);
      }
      last_was_tab = true;
    }

    bool operator() (int event, const std::vector<int>& param) override
    {
      if (!event)
        return true;
      if (event == CarriageReturn)
        return false;
      if (event == Escape || event == CtrlC) {
        cancelled = true;
        response.clear();
        return false;
      }
      if (event == Tab) {
        do_tab_complete();
        return true;
      }

      last_was_tab = false;
      if (event == Backspace || event == Ctrl ('h')) {
        if (response.size()) {
          response.pop_back();
          redraw();
        }
        else if (showing_completions)
          redraw();
      }
      else if (event == Ctrl ('u')) {
        response.clear();
        redraw();
      }
      else if (event == Ctrl ('w')) {
        while (response.size() && response.back() == '/')
          response.pop_back();
        while (response.size() && response.back() != '/' && response.back() != ' ')
          response.pop_back();
        redraw();
      }
      else if (event >= 32 && event <= 126) {
        response += char(event);
        if (showing_completions)
          redraw();
        else {
          std::cout << char(event);
          std::cout.flush();
        }
      }
      return true;
    }

    const std::string& prompt;
    bool complete_path;
    bool cancelled;
    bool last_was_tab;
    bool showing_completions;
    std::string response;
  } callback (prompt, complete_path);

  EventLoop (callback).run();
  std::cout << CursorOff << ClearToEndOfScreen;
  std::cout.flush();

  if (callback.cancelled || (!allow_empty && callback.response.empty()))
    return false;
  value = callback.response;
  return true;
}






std::string clean_filename_input (std::string filename)
{
  filename = strip (filename);
  if (filename.size() >= 2 &&
      ((filename.front() == '"' && filename.back() == '"') ||
       (filename.front() == '\'' && filename.back() == '\'')))
    filename = filename.substr (1, filename.size() - 2);
  if (filename == "~" || (filename.size() >= 2 && filename[0] == '~' && filename[1] == '/')) {
    try { filename = Path::home() + filename.substr (1); }
    catch (...) { }
  }
  return filename;
}






bool query_float (const std::string& prompt, value_type& value, bool& cleared)
{
  std::string s;
  cleared = false;
  if (!query_string (prompt, s, false, true))
    return false;
  s = strip (s);
  if (s.empty()) {
    cleared = true;
    return true;
  }
  try {
    value = to<value_type> (s);
    return std::isfinite (value);
  }
  catch (Exception& E) {
    WARN ("invalid floating-point value: \"" + s + "\"");
    return false;
  }
}






bool query_range (const std::string& prompt, value_type& vmin, value_type& vmax, bool& cleared)
{
  std::string s;
  cleared = false;
  if (!query_string (prompt, s, false, true))
    return false;
  s = strip (s);
  if (s.empty()) {
    cleared = true;
    return true;
  }
  const auto tokens = split (s, " ,", true);
  if (tokens.size() != 2) {
    WARN ("expected two values 'min max' (or empty to autoscale)");
    return false;
  }
  try {
    const value_type a = to<value_type> (tokens[0]);
    const value_type b = to<value_type> (tokens[1]);
    if (!std::isfinite (a) || !std::isfinite (b) || b <= a) {
      WARN ("invalid range: min must be less than max");
      return false;
    }
    vmin = a;
    vmax = b;
    return true;
  }
  catch (Exception& E) {
    WARN ("invalid range values: \"" + s + "\"");
    return false;
  }
}






value_type compute_zoom (const ImageType& image, value_type factor)
{
  const int cw = cell_width() > 0 ? cell_width() : DEFAULT_CELL_WIDTH;
  const int sixel_x0 = show_text ? cw : 0;
  bool has_visible_overlay = false;
  for (const auto& ovl : overlays)
    if (ovl.visible) { has_visible_overlay = true; break; }
  const int right_cbar = (colorbar && has_visible_overlay) ? 2 * COLOURBAR_WIDTH : 0;
  const int avail_px = std::max (1, DEFAULT_TERMINAL_COLS * cw - sixel_x0 - 2 * COLOURBAR_WIDTH - right_cbar);

  default_type total_mm = 0.0;
  if (orthoview)
    total_mm = image.size(1) * image.spacing(1) + 2.0 * image.size(0) * image.spacing(0);
  else
    total_mm = image.size(x_axis) * image.spacing(x_axis);

  const value_type z = factor * value_type (avail_px / total_mm);
  DEBUG ("computed zoom: " + str(z) + " px/mm (factor=" + str(factor) +
      ", target_width=" + str(avail_px) + " px, cell_width=" + str(cw) + " px, extent=" + str(total_mm) + " mm)");
  return z;
}






bool map_focus_from_scanner (const Eigen::Vector3d& scanner, const ImageType& target, vector<int>& out_focus)
{
  const Eigen::Vector3d vox = Transform (target).scanner2voxel * scanner;
  if (vox[0] >= -0.5 && vox[0] <= target.size(0) - 0.5 &&
      vox[1] >= -0.5 && vox[1] <= target.size(1) - 0.5 &&
      vox[2] >= -0.5 && vox[2] <= target.size(2) - 0.5) {
    for (int a = 0; a < 3; ++a)
      out_focus[a] = std::max (0, std::min (int(std::round (vox[a])), int(target.size(a)) - 1));
    return true;
  }
  return false;
}






void switch_image (size_t new_idx, bool map_focus = true)
{
  if (images.empty())
    return;
  new_idx %= images.size();
  const size_t old_idx = current_image_idx;
  Eigen::Vector3d scanner;
  bool have_scanner = false;
  if (old_idx < images.size()) {
    images[old_idx].focus = focus;
    images[old_idx].high_axis = high_axis;
    if (map_focus && old_idx != new_idx) {
      scanner = Transform (images[old_idx].image).voxel2scanner * Eigen::Vector3d (focus[0], focus[1], focus[2]);
      have_scanner = true;
    }
  }

  current_image_idx = new_idx;
  auto& next = images[current_image_idx];
  high_axis = next.high_axis;
  if (!have_scanner || !map_focus_from_scanner (scanner, next.image, focus))
    focus = next.focus;

  if (plot_axis >= int(next.image.ndim()))
    plot_axis = next.image.ndim() - 1;

  zoom = compute_zoom (next.image, zoom_factor);
  std::cout << ClearScreen;
}






class CallBack : public EventLoop::CallBack
{
  public:
    CallBack () : xp (0), yp (0), drag_panel (-1), last_log_count (0), need_update (true) { }

    bool operator() (int event, const std::vector<int>& param) override
    {
      auto& entry = images[current_image_idx];
      auto& image = entry.image;
      auto& colourmaps = entry.colourmaps;

      if (!event) {
        if (log_mode != LOG_OFF && log_messages().size() != last_log_count)
          need_update = true;
        if (need_update) {
          need_update = false;
          std::cout << CursorHome << display (image, colourmaps);
          std::cout.flush();
          last_log_count = log_messages().size();
        }
        return true;;
      }

      if (event == 'q' || event == VT::CtrlC)
        return false;

      if (event == MouseEvent) {
        auto button = mouse_button (param[0]);
        bool mod = mouse_modifier (param[0]);
        int x = param[1];
        int y = param[2];

        if (mouse_mode() == MouseModeX10) {
          if (x-xp > 127) xp += 256;
          if (xp-x > 127) xp -= 256;
          if (y-yp > 127) yp += 256;
          if (yp-y > 127) yp -= 256;
        }

        auto set_focus_from_pixel = [&] (int mx, int my, bool allow_switch_panel) -> bool {
          const int sixel_x0 = show_text ? cell_width() : 0;
          const int sixel_y0 = show_text ? cell_height() : 0;
          const int sx = (mx - 1) - sixel_x0;
          const int sy = (my - 1) - sixel_y0;

          const PanelRect* target = nullptr;
          if (!allow_switch_panel && drag_panel >= 0) {
            for (const auto& p : panels) {
              if (p.slice_axis == drag_panel) {
                target = &p;
                break;
              }
            }
          }
          if (!target) {
            for (const auto& p : panels) {
              if (sx >= p.x0 && sx < p.x0 + p.width && sy >= p.y0 && sy < p.y0 + p.height) {
                target = &p;
                break;
              }
            }
          }
          if (!target)
            return false;

          if (allow_switch_panel) {
            slice_axis = target->slice_axis;
            set_axes();
            drag_panel = target->slice_axis;
          }

          const double px = sx - target->x0;
          const double py = sy - target->img_y0;
          const int fx = std::round ((target->x_dim - (px + 0.5)) / (image.spacing(target->x_axis) * zoom) - 0.5);
          const int fy = std::round ((target->y_dim - (py + 0.5)) / (image.spacing(target->y_axis) * zoom) - 0.5);
          focus[target->x_axis] = std::max (0, std::min (fx, int(image.size(target->x_axis)) - 1));
          focus[target->y_axis] = std::max (0, std::min (fy, int(image.size(target->y_axis)) - 1));

          DEBUG (MR::printf ("pixel click/drag (%d,%d) -> sixel(%d,%d) panel=%d -> focus[%d]=%d focus[%d]=%d",
                mx, my, sx, sy, target->slice_axis,
                target->x_axis, focus[target->x_axis],
                target->y_axis, focus[target->y_axis]));
          return true;
        };

        switch (button) {
          case MouseWheelUp:
            focus[slice_axis] += mod ? 10 : 1;
            need_update = true;
            break;
          case MouseWheelDown:
            focus[slice_axis] -= mod ? 10 : 1;
            need_update = true;
            break;
          case MouseWheelLeft:
            event = mod ? (ShiftMask | Left) : Left;
            break;
          case MouseWheelRight:
            event = mod ? (ShiftMask | Right) : Right;
            break;
          case MouseLeft:
            if (mouse_mode() == MouseModeSGRPixel) {
              drag_panel = -1;
              if (set_focus_from_pixel (x, y, true))
                need_update = true;
            }
            break;
          case MouseMoveLeft:
            if (mouse_mode() == MouseModeSGRPixel) {
              if (set_focus_from_pixel (x, y, false))
                need_update = true;
            }
            else {
              focus[x_axis] += xp-x;
              focus[y_axis] += yp-y;
              need_update = true;
            }
            break;
          case MouseMoveRight: {
            auto& target_cmap = (arrow_mode == ARROW_OVERLAY_COLOUR && !overlays.empty())
              ? overlays[active_overlay_idx].cmap : colourmaps[1];
            if (mouse_mode() == MouseModeSGRPixel) {
              const float cw = cell_width() > 0 ? float(cell_width()) : 10.0f;
              const float ch = cell_height() > 0 ? float(cell_height()) : 20.0f;
              target_cmap.update_scaling ((x - xp) / cw, (y - yp) / ch);
            }
            else {
              target_cmap.update_scaling (x-xp, y-yp);
            }
            need_update = true;
          } break;
          case MouseRelease:
            drag_panel = -1;
            break;
          default: break;
        }

        xp = x;
        yp = y;
        if (event == MouseEvent)
          return true;
      }

      need_update = true;

      if (overlay_prefix) {
        overlay_prefix = false;
        auto require_overlay = [&] () -> Overlay* {
          if (overlays.empty()) {
            WARN ("no overlay loaded (use 'o o' to open an overlay)");
            return nullptr;
          }
          return &overlays[active_overlay_idx];
        };

        switch (event) {
          case Escape:
            break;
          case 'o':
          case Ctrl ('o'): {
            std::string filename;
            if (query_string ("open overlay: ", filename, true)) {
              filename = clean_filename_input (filename);
              try {
                auto img = Image<value_type>::open (filename);
                overlays.emplace_back (std::move (img), default_overlay_cmap_ID, levels, interpolate);
                active_overlay_idx = overlays.size() - 1;
                std::cout << ClearScreen;
                INFO ("opened overlay: " + overlays[active_overlay_idx].image.name());
              }
              catch (Exception& E) {
                E.display();
              }
            }
          } break;
          case 'w':
          case Ctrl ('w'): {
            if (auto* ovl = require_overlay()) {
              const std::string closed_name = ovl->image.name();
              overlays.erase (overlays.begin() + active_overlay_idx);
              if (active_overlay_idx >= overlays.size() && !overlays.empty())
                active_overlay_idx = overlays.size() - 1;
              if (overlays.empty() && arrow_mode == ARROW_OVERLAY_COLOUR)
                arrow_mode = x_arrow_mode;
              std::cout << ClearScreen;
              INFO ("closed overlay: " + closed_name);
            }
          } break;
          case 'v':
          case ' ': {
            if (auto* ovl = require_overlay()) {
              ovl->visible = !ovl->visible;
              std::cout << ClearScreen;
            }
          } break;
          case Tab:
            if (overlays.size() > 1)
              active_overlay_idx = (active_overlay_idx + 1) % overlays.size();
            break;
          case ShiftTab:
            if (overlays.size() > 1)
              active_overlay_idx = (active_overlay_idx + overlays.size() - 1) % overlays.size();
            break;
          case 'r': {
            if (auto* ovl = require_overlay()) {
              value_type vmin = 0, vmax = 0;
              bool cleared = false;
              if (query_range ("overlay range (min max, empty=auto): ", vmin, vmax, cleared)) {
                if (cleared)
                  ovl->cmap.invalidate_scaling();
                else
                  ovl->cmap.set_scaling_min_max (vmin, vmax);
              }
            }
          } break;
          case 'a': {
            if (auto* ovl = require_overlay())
              ovl->cmap.invalidate_scaling();
          } break;
          case 'b': {
            if (require_overlay())
              arrow_mode = (arrow_mode == ARROW_OVERLAY_COLOUR) ? x_arrow_mode : ARROW_OVERLAY_COLOUR;
          } break;
          case 't': {
            if (auto* ovl = require_overlay()) {
              value_type v = 0;
              bool cleared = false;
              if (query_float ("overlay lower threshold (empty=none): ", v, cleared))
                ovl->thresh_min = cleared ? NaN : v;
            }
          } break;
          case 'T': {
            if (auto* ovl = require_overlay()) {
              value_type v = 0;
              bool cleared = false;
              if (query_float ("overlay upper threshold (empty=none): ", v, cleared))
                ovl->thresh_max = cleared ? NaN : v;
            }
          } break;
          case 'i': {
            if (auto* ovl = require_overlay())
              ovl->interpolate = !ovl->interpolate;
          } break;
          case 'l': {
            if (auto* ovl = require_overlay()) {
              int n = 0;
              if (query_int ("select overlay colourmap levels: ", n, 1, 250))
                ovl->cmap.set_levels (n);
            }
          } break;
          case '[': {
            if (auto* ovl = require_overlay()) {
              if (ovl->image.ndim() > 3) {
                ssize_t idx = ovl->image.index(3) - 1;
                if (idx < 0) idx = ovl->image.size(3) - 1;
                ovl->image.index(3) = idx;
              }
            }
          } break;
          case ']': {
            if (auto* ovl = require_overlay()) {
              if (ovl->image.ndim() > 3) {
                ssize_t idx = ovl->image.index(3) + 1;
                if (idx >= ovl->image.size(3)) idx = 0;
                ovl->image.index(3) = idx;
              }
            }
          } break;
          default:
            if (event >= '1' && event <= '9') {
              if (auto* ovl = require_overlay()) {
                const size_t idx = event - '1';
                if (idx < colourmap_choices_std.size())
                  ovl->cmap.ID = idx;
              }
            }
            break;
        }
        return true;
      }

      auto step_axis = [&] (int axis, int delta) {
        if (axis < 0 || axis >= int(image.ndim()))
          return;
        ssize_t idx = image.index(axis) + delta;
        if (idx < 0)
          idx = image.size(axis) - 1;
        else if (idx >= image.size(axis))
          idx = 0;
        image.index(axis) = idx;
      };

      switch (event) {
        case Up:
          switch(arrow_mode) {
            case ARROW_SLICEVOL:       ++focus[slice_axis];   break;
            case ARROW_CROSSHAIR:      ++focus[y_axis]; break;
            case ARROW_COLOUR:         colourmaps[1].update_scaling (0, -1); break;
            case ARROW_OVERLAY_COLOUR: if (!overlays.empty()) overlays[active_overlay_idx].cmap.update_scaling (0, -1); break;
            default: break;
          } break;
        case Down:
          switch(arrow_mode) {
            case ARROW_SLICEVOL:       --focus[slice_axis];   break;
            case ARROW_CROSSHAIR:      --focus[y_axis]; break;
            case ARROW_COLOUR:         colourmaps[1].update_scaling (0, 1); break;
            case ARROW_OVERLAY_COLOUR: if (!overlays.empty()) overlays[active_overlay_idx].cmap.update_scaling (0, 1); break;
            default: break;
          } break;
        case ShiftMask | Up:
          switch(arrow_mode) {
            case ARROW_SLICEVOL:       focus[slice_axis] += 10; break;
            case ARROW_CROSSHAIR:      focus[y_axis] += 10; break;
            case ARROW_COLOUR:         colourmaps[1].update_scaling (0, -10); break;
            case ARROW_OVERLAY_COLOUR: if (!overlays.empty()) overlays[active_overlay_idx].cmap.update_scaling (0, -10); break;
            default: break;
          } break;
        case ShiftMask | Down:
          switch(arrow_mode) {
            case ARROW_SLICEVOL:       focus[slice_axis] -= 10; break;
            case ARROW_CROSSHAIR:      focus[y_axis] -= 10; break;
            case ARROW_COLOUR:         colourmaps[1].update_scaling (0, 10); break;
            case ARROW_OVERLAY_COLOUR: if (!overlays.empty()) overlays[active_overlay_idx].cmap.update_scaling (0, 10); break;
            default: break;
          } break;
        case Left:
          switch(arrow_mode) {
            case ARROW_SLICEVOL:       step_axis (3, -1); break;
            case ARROW_CROSSHAIR:      ++focus[x_axis]; break;
            case ARROW_COLOUR:         colourmaps[1].update_scaling (-1, 0); break;
            case ARROW_OVERLAY_COLOUR: if (!overlays.empty()) overlays[active_overlay_idx].cmap.update_scaling (-1, 0); break;
            default: break;
          } break;
        case Right:
          switch(arrow_mode) {
            case ARROW_SLICEVOL:       step_axis (3, +1); break;
            case ARROW_CROSSHAIR:      --focus[x_axis]; break;
            case ARROW_COLOUR:         colourmaps[1].update_scaling (1, 0); break;
            case ARROW_OVERLAY_COLOUR: if (!overlays.empty()) overlays[active_overlay_idx].cmap.update_scaling (1, 0); break;
            default: break;
          } break;
        case ShiftMask | Left:
          switch(arrow_mode) {
            case ARROW_SLICEVOL:       step_axis (high_axis, -1); break;
            case ARROW_CROSSHAIR:      focus[x_axis] += 10; break;
            case ARROW_COLOUR:         colourmaps[1].update_scaling (-10, 0); break;
            case ARROW_OVERLAY_COLOUR: if (!overlays.empty()) overlays[active_overlay_idx].cmap.update_scaling (-10, 0); break;
            default: break;
          } break;
        case ShiftMask | Right:
          switch(arrow_mode) {
            case ARROW_SLICEVOL:       step_axis (high_axis, +1); break;
            case ARROW_CROSSHAIR:      focus[x_axis] -= 10; break;
            case ARROW_COLOUR:         colourmaps[1].update_scaling (10, 0); break;
            case ARROW_OVERLAY_COLOUR: if (!overlays.empty()) overlays[active_overlay_idx].cmap.update_scaling (10, 0); break;
            default: break;
          } break;
        case '[': step_axis (high_axis, -1); break;
        case ']': step_axis (high_axis, +1); break;
        case 'f': crosshair = !crosshair; break;
        case 'g': {
                    int n;
                    if (image.ndim() > 3) {
                      if (query_int ("go to volume (axis 3) [0 ... " + str(image.size(3)-1) + "]: ",
                            n, 0, image.size(3)-1))
                        image.index(3) = n;
                    }
                    else {
                      if (query_int ("go to slice [0 ... " + str(image.size(slice_axis)-1) + "]: ",
                            n, 0, image.size(slice_axis)-1))
                        focus[slice_axis] = n;
                    }
                  } break;
        case 'G': {
                    if (high_axis < 0) {
                      need_update = false;
                      break;
                    }
                    int n;
                    if (query_int ("go to index (axis " + str(high_axis) + ") [0 ... " + str(image.size(high_axis)-1) + "]: ",
                          n, 0, image.size(high_axis)-1))
                      image.index(high_axis) = n;
                  } break;
        case 'd': if (image.ndim() > 4) { high_axis = (high_axis - 3) % (image.ndim() - 4) + 4; } break;
        case 'a': slice_axis = 2; if (!orthoview) std::cout << ClearScreen; break;
        case 's': slice_axis = 0; if (!orthoview) std::cout << ClearScreen; break;
        case 'c': slice_axis = 1; if (!orthoview) std::cout << ClearScreen; break;
        case 'v': orthoview = !orthoview; std::cout << ClearScreen; break;
        case 'o': overlay_prefix = true; break;
        case 't': show_text = colorbar = !show_text; std::cout << ClearScreen; break;
        case 'm': show_image = !show_image; std::cout << ClearScreen; break;
        case 'r': focus[x_axis] = std::round (image.size(x_axis)/2); focus[x_axis] = std::round (image.size(x_axis)/2);
                  focus[slice_axis] = std::round (image.size(slice_axis)/2); break;
        case 'i': interpolate = !interpolate; break;
        case '+': zoom_factor *= 1.1; zoom = compute_zoom (image, zoom_factor); std::cout << ClearScreen; break;
        case '-': zoom_factor /= 1.1; zoom = compute_zoom (image, zoom_factor); std::cout << ClearScreen; break;
        case ' ':
        case 'x': arrow_mode = x_arrow_mode = (x_arrow_mode == ARROW_SLICEVOL) ? ARROW_CROSSHAIR : ARROW_SLICEVOL; break;
        case 'b': arrow_mode = (arrow_mode == ARROW_COLOUR) ? x_arrow_mode : ARROW_COLOUR; break;
        case Escape: colourmaps[1].invalidate_scaling(); break;
        case 'l': {
                    int n;
                    if (query_int ("select number of levels: ", n, 1, 254)) {
                      levels = n;
                      colourmaps[1].set_levels (levels);
                    }
                  } break;
        case 'L': log_mode = (log_mode == LOG_TAIL) ? LOG_OFF : LOG_TAIL; break;
        case 'p': do_plot = query_int ("select plot axis [0 ... "+str(image.ndim()-1)+"]: ",
                      plot_axis, 0, image.ndim()-1);
                  if (!do_plot) std::cout << ClearScreen;
                  break;
        case Tab:
          if (images.size() > 1) {
            switch_image ((current_image_idx + 1) % images.size());
            drag_panel = -1;
          }
          else
            need_update = false;
          break;
        case ShiftTab:
          if (images.size() > 1) {
            switch_image ((current_image_idx + images.size() - 1) % images.size());
            drag_panel = -1;
          }
          else
            need_update = false;
          break;
        case Ctrl ('o'): {
                           std::string filename;
                           if (query_string ("open image: ", filename, true)) {
                             filename = clean_filename_input (filename);
                             try {
                               auto img = Image<value_type>::open (filename);
                               images.emplace_back (std::move (img), default_colourmap_ID, levels);
                               switch_image (images.size() - 1);
                               drag_panel = -1;
                               INFO ("opened image: " + images[current_image_idx].image.name());
                             }
                             catch (Exception& E) {
                               E.display();
                             }
                           }
                         } break;
        case Ctrl ('w'): {
                           if (images.size() <= 1) {
                             INFO ("closed last image: " + image.name());
                             return false;
                           }
                           const std::string closed_name = image.name();
                           const Eigen::Vector3d scanner =
                             Transform (image).voxel2scanner * Eigen::Vector3d (focus[0], focus[1], focus[2]);
                           images.erase (images.begin() + current_image_idx);
                           if (current_image_idx >= images.size())
                             current_image_idx = images.size() - 1;
                           auto& next = images[current_image_idx];
                           high_axis = next.high_axis;
                           if (!map_focus_from_scanner (scanner, next.image, focus))
                             focus = next.focus;
                           if (plot_axis >= int(next.image.ndim()))
                             plot_axis = next.image.ndim() - 1;
                           zoom = compute_zoom (next.image, zoom_factor);
                           drag_panel = -1;
                           std::cout << ClearScreen;
                           INFO ("closed image: " + closed_name);
                         } break;
        case '?': show_help(); break;

        default:
                  if (event >= '1' && event <= '9') {
                    size_t idx = event - '1';
                    if (idx < colourmap_choices_std.size()) {
                      colourmaps[1].ID = idx;
                      break;
                    }
                  }
                  /* for debugging purposes:
                  std::cerr << std::hex << event << " ( ";
                  for (const auto x : param)
                    std::cerr << x << " ";
                  std::cerr << ") "; */
                  need_update = false; break;
      }


      return true;
    }


  private:
    int xp, yp;
    int drag_panel;
    size_t last_log_count;
    bool need_update;
};







void run ()
{
  size_t projection_axes[3] = {get_options("sagittal").size(), get_options("coronal").size(), get_options("axial").size()};
  size_t psum = 0;
  for (int i = 0; i < 3; ++i) {
    if (projection_axes[i]) { ++psum; slice_axis = i; }
    if (psum > 1) throw Exception("Projection axes options are mutually exclusive.");
  }
  orthoview = psum == 0;
  set_axes();

  default_colourmap_ID = get_option_value ("colourmap", 0);
  default_overlay_cmap_ID = find_colourmap_id ("hot");

  //CONF option: MRPeekColourmapLevels
  //CONF default: 32
  //CONF set the default number of colourmap levels to use within mrpeek
  levels = get_option_value ("levels", File::Config::get_int ("MRPeekColourmapLevels", levels));

  images.clear();
  for (size_t i = 0; i < argument.size(); ++i)
    images.emplace_back (Image<value_type>::open (argument[i]), default_colourmap_ID, levels);

  current_image_idx = 0;
  auto& first = images[0];
  high_axis = first.high_axis;
  focus = first.focus;

  do_plot = get_options ("plot").size();
  plot_axis = get_option_value ("plot", plot_axis);
  if (plot_axis >= int(first.image.ndim()))
    throw Exception("plot axis larger than image dimension, needs to be in [0..." + str(first.image.ndim()-1) + "].");

  auto opt = get_options ("range");
  if (opt.size()) {
    for (auto& entry : images)
      entry.colourmaps[1].set_scaling_min_max (opt[0][0], opt[0][1]);
  }

  opt = get_options ("percentile_range");
  if (opt.size()) {
    pmin = opt[0][0];
    pmax = opt[0][1];
  }

  opt = get_options ("focus");
  if (opt.size()) {
    vector<default_type> p = opt[0][0];
    if (p.size() > first.image.ndim())
      throw Exception ("number of indices passed to -focus option exceeds image dimensions");
    for (unsigned int n = 0; n < p.size(); ++n) {
      if (std::isfinite (p[n])) {
        p[n] = Math::round<default_type>(p[n]);
        if (p[n] < 0 || p[n] > first.image.size(n)-1)
          throw Exception ("position passed to -focus option is out of bounds for axis "+str(n));
        if (n < 3)
          focus[n] = first.focus[n] = p[n];
        else
          first.image.index(n) = p[n];
      }
    }
  }

  if (get_options ("nocrosshairs").size())
    crosshair = false;

  //CONF option: MRPeekZoom
  zoom_factor = get_option_value ("zoom", MR::File::Config::get_float ("MRPeekZoom", 1.0f));
  if (zoom_factor <= 0)
    throw Exception ("zoom value needs to be positive");

  interpolate = get_options ("interpolation").size();
  colorbar = show_text = !get_options ("notext").size();
  show_image = !get_options ("noimage").size();

  overlays.clear();
  active_overlay_idx = 0;
  for (const auto& o : App::option) {
    if (o.opt->is ("overlay.load")) {
      overlays.emplace_back (Image<value_type>::open (o[0]), default_overlay_cmap_ID, levels, interpolate);
    }
    else if (o.opt->is ("overlay.colourmap")) {
      if (overlays.empty()) throw Exception ("-overlay.colourmap must follow -overlay.load");
      overlays.back().cmap.ID = o[0];
    }
    else if (o.opt->is ("overlay.range")) {
      if (overlays.empty()) throw Exception ("-overlay.range must follow -overlay.load");
      overlays.back().cmap.set_scaling_min_max (o[0], o[1]);
    }
    else if (o.opt->is ("overlay.threshold_min")) {
      if (overlays.empty()) throw Exception ("-overlay.threshold_min must follow -overlay.load");
      overlays.back().thresh_min = o[0];
    }
    else if (o.opt->is ("overlay.threshold_max")) {
      if (overlays.empty()) throw Exception ("-overlay.threshold_max must follow -overlay.load");
      overlays.back().thresh_max = o[0];
    }
    else if (o.opt->is ("overlay.no_threshold_min")) {
      if (overlays.empty()) throw Exception ("-overlay.no_threshold_min must follow -overlay.load");
      overlays.back().thresh_min = NaN;
    }
    else if (o.opt->is ("overlay.no_threshold_max")) {
      if (overlays.empty()) throw Exception ("-overlay.no_threshold_max must follow -overlay.load");
      overlays.back().thresh_max = NaN;
    }
    else if (o.opt->is ("overlay.levels")) {
      if (overlays.empty()) throw Exception ("-overlay.levels must follow -overlay.load");
      overlays.back().cmap.set_levels (o[0]);
    }
    else if (o.opt->is ("overlay.interpolation")) {
      if (overlays.empty()) throw Exception ("-overlay.interpolation must follow -overlay.load");
      overlays.back().interpolate = o[0];
    }
  }

#ifdef MRTRIX_WINDOWS
  interactive = false;
  for (size_t i = 0; i < images.size(); ++i) {
    current_image_idx = i;
    focus = images[i].focus;
    high_axis = images[i].high_axis;
    zoom = compute_zoom (images[i].image, zoom_factor);
    INFO ("zoom: " + str(zoom));
    std::cout << display (images[i].image, images[i].colourmaps) << "\n";
  }
#else
  interactive = isatty (STDOUT_FILENO);
  if (get_options ("batch").size())
    interactive = false;

  if (!interactive) {
    for (size_t i = 0; i < images.size(); ++i) {
      current_image_idx = i;
      focus = images[i].focus;
      high_axis = images[i].high_axis;
      zoom = compute_zoom (images[i].image, zoom_factor);
      INFO ("zoom: " + str(zoom));
      std::cout << display (images[i].image, images[i].colourmaps) << "\n";
    }
    return;
  }

  log_mode = (App::log_level >= 2) ? LOG_TAIL : LOG_LATEST;

  try {
    // start loop
    enter_raw_mode();
    Sixel::init();
    zoom = compute_zoom (images[0].image, zoom_factor);
    INFO ("zoom: " + str(zoom));
    std::cout << ClearScreen;

    CallBack callback;
    EventLoop event_loop (callback);
    event_loop.run();
    exit_raw_mode();
  }
  catch (...) {
    exit_raw_mode();
    throw;
  }
#endif
}
