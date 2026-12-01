// DESCRIPTION: Inherited typedefs as qualifiers for static members and types
// SPDX-FileCopyrightText: 2026 Antmicro
// SPDX-License-Identifier: CC0-1.0

class Wrapper #(type T = byte);
  typedef T value_t;

  static function int width();
    return $bits(T);
  endfunction
endclass

class Base #(type T = byte);
  typedef Wrapper#(T) public_t;
  protected typedef Wrapper#(T) protected_t;
  local typedef Wrapper#(T) private_t;

  static function int privateWidth();
    return Base#(T)::private_t::width();
  endfunction
endclass

virtual class Mid extends Base#(shortint);
endclass

class Leaf extends Mid;
  static function bit protectedWidthsMatch();
    return Leaf::protected_t::width() == 16 && Base#(shortint)::protected_t::width() == 16;
  endfunction
endclass

class Wide extends Base#(longint);
endclass

class Shadow extends Mid;
  typedef Wrapper#(int) public_t;
endclass

module t;
  Leaf::public_t::value_t leaf_value;
  Wide::public_t::value_t wide_value;

  initial begin
    if ($bits(leaf_value) != 16 || $bits(wide_value) != 64) $stop;
    if (Base#(byte)::public_t::width() != 8) $stop;
    if (Mid::public_t::width() != 16) $stop;
    if (Leaf::public_t::width() != 16) $stop;
    if (Wide::public_t::width() != 64) $stop;
    if (Shadow::public_t::width() != 32) $stop;
    if (!Leaf::protectedWidthsMatch()) $stop;
    if (Leaf::privateWidth() != 16) $stop;
    $write("*-* All Finished *-*\n");
    $finish;
  end
endmodule
