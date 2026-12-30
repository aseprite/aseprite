// Aseprite
// Copyright (C) 2018-present  Igara Studio S.A.
// Copyright (C) 2018  David Capello
//
// This program is distributed under the terms of
// the End-User License Agreement for Aseprite.

#ifdef HAVE_CONFIG_H
  #include "config.h"
#endif

#include "app/cmd/remove_cel.h"
#include "app/cmd/replace_image.h"
#include "app/cmd/set_cel_image.h"
#include "app/cmd/set_cel_opacity.h"
#include "app/cmd/set_cel_position.h"
#include "app/cmd/set_cel_zindex.h"
#include "app/doc_api.h"
#include "app/script/docobj.h"
#include "app/script/engine.h"
#include "app/script/luacpp.h"
#include "app/script/userdata.h"
#include "doc/cel.h"
#include "doc/sprite.h"

namespace app { namespace script {

using namespace doc;

namespace {

LUA_FUNCTION(Cel_eq)
{
  const auto a = may_get_docobj<Cel>(L, 1);
  const auto b = may_get_docobj<Cel>(L, 2);
  lua_pushboolean(L, (!a && !b) || (a && b && a->id() == b->id()));
  return 1;
}

LUA_FUNCTION(Cel_get_sprite)
{
  const auto cel = get_docobj<Cel>(L, 1);
  push_docobj(L, cel->sprite());
  return 1;
}

LUA_FUNCTION(Cel_get_layer)
{
  const auto cel = get_docobj<Cel>(L, 1);
  push_docobj(L, (Layer*)cel->layer());
  return 1;
}

LUA_FUNCTION(Cel_get_frame)
{
  const auto cel = get_docobj<Cel>(L, 1);
  if (auto sprite = cel->sprite())
    push_sprite_frame(L, sprite, cel->frame());
  else
    lua_pushnil(L);
  return 1;
}

LUA_FUNCTION(Cel_get_frameNumber)
{
  const auto cel = get_docobj<Cel>(L, 1);
  lua_pushinteger(L, cel->frame() + 1);
  return 1;
}

LUA_FUNCTION(Cel_get_image)
{
  auto cel = get_docobj<Cel>(L, 1);
  push_cel_image(L, cel);
  return 1;
}

LUA_FUNCTION(Cel_get_position)
{
  const auto cel = get_docobj<Cel>(L, 1);
  push_new<gfx::Point>(L, cel->position());
  return 1;
}

LUA_FUNCTION(Cel_get_bounds)
{
  const auto cel = get_docobj<Cel>(L, 1);
  push_new<gfx::Rect>(L, cel->bounds());
  return 1;
}

LUA_FUNCTION(Cel_get_opacity)
{
  const auto cel = get_docobj<Cel>(L, 1);
  lua_pushinteger(L, cel->opacity());
  return 1;
}

LUA_FUNCTION(Cel_get_zIndex)
{
  const auto cel = get_docobj<Cel>(L, 1);
  lua_pushinteger(L, cel->zIndex());
  return 1;
}

LUA_FUNCTION(Cel_set_frame)
{
  const auto cel = get_docobj<Cel>(L, 1);
  doc::frame_t frame = get_frame_number_from_arg(L, 2);

  if (cel->frame() == frame)
    return 0;

  Doc* doc = static_cast<Doc*>(cel->document());
  Tx tx(doc);
  DocApi api = doc->getApi(tx);
  api.moveCel(cel->layer(), cel->frame(), cel->layer(), frame);
  tx.commit();
  return 0;
}

LUA_FUNCTION(Cel_set_image)
{
  auto cel = get_docobj<Cel>(L, 1);
  Tx tx(cel->sprite());
  if (may_get_obj<Image>(L, 2)) {
    const auto* srcImage = get_image_from_arg(L, 2);
    const ImageRef newImage(Image::createCopy(srcImage));
    if (cel->image())
      tx(new cmd::ReplaceImage(cel->sprite(), cel->imageRef(), newImage));
    else
      tx(new cmd::SetCelImage(cel, newImage));
  }
  else if (lua_isnil(L, 2)) {
    if (cel->keepEmptyCel())
      tx(new cmd::SetCelImage(cel, nullptr));
    else
      tx(new cmd::RemoveCel(cel));
  }
  tx.commit();
  return 0;
}

LUA_FUNCTION(Cel_set_position)
{
  auto cel = get_docobj<Cel>(L, 1);
  const gfx::Point pos = convert_args_into_point(L, 2);
  if (cel->position() != pos) {
    Tx tx(cel->sprite());
    tx(new cmd::SetCelPosition(cel, pos));
    tx.commit();
  }
  return 0;
}

LUA_FUNCTION(Cel_set_opacity)
{
  auto cel = get_docobj<Cel>(L, 1);
  int opacity = lua_tointeger(L, 2);

  if (cel->opacity() != opacity) {
    Tx tx(cel->sprite());
    tx(new cmd::SetCelOpacity(cel, opacity));
    tx.commit();
  }
  return 0;
}

LUA_FUNCTION(Cel_set_zIndex)
{
  auto cel = get_docobj<Cel>(L, 1);
  int zindex = lua_tointeger(L, 2);

  if (cel->zIndex() != zindex) {
    Tx tx(cel->sprite());
    tx(new cmd::SetCelZIndex(cel, zindex));
    tx.commit();
  }
  return 0;
}

const luaL_Reg Cel_methods[] = {
  { "__eq",  Cel_eq  },
  { nullptr, nullptr }
};

const Property Cel_properties[] = {
  { "sprite",      Cel_get_sprite,               nullptr                      },
  { "layer",       Cel_get_layer,                nullptr                      },
  { "frame",       Cel_get_frame,                Cel_set_frame                },
  { "frameNumber", Cel_get_frameNumber,          Cel_set_frame                },
  { "image",       Cel_get_image,                Cel_set_image                },
  { "bounds",      Cel_get_bounds,               nullptr                      },
  { "position",    Cel_get_position,             Cel_set_position             },
  { "opacity",     Cel_get_opacity,              Cel_set_opacity              },
  { "zIndex",      Cel_get_zIndex,               Cel_set_zIndex               },
  { "color",       UserData_get_color<Cel>,      UserData_set_color<Cel>      },
  { "data",        UserData_get_text<Cel>,       UserData_set_text<Cel>       },
  { "properties",  UserData_get_properties<Cel>, UserData_set_properties<Cel> },
  { nullptr,       nullptr,                      nullptr                      }
};
DEF_ITERATOR_PAIRS(Cel);
} // anonymous namespace

DEF_MTNAME(Cel);

LUA_FUNCTION(register_cel_class)
{
  using Cel = doc::Cel;
  REG_CLASS(L, Cel);
  REG_CLASS_PROPERTIES(L, Cel);
  return 0;
}

void push_sprite_cel(lua_State* L, Cel* cel)
{
  push_docobj(L, cel);
}

}} // namespace app::script
