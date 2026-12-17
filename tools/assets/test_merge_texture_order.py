"""Replacing a texture must not move it to the end of the GPU array."""
from pathlib import Path
import struct
import tempfile
import unittest
from types import SimpleNamespace
from unittest.mock import patch

import merge_pak


class TextureMergeTests(unittest.TestCase):
    def test_reverse_replacement_keeps_slots_and_blobs(self):
        with tempfile.TemporaryDirectory() as d:
            empty, base, result = [Path(d)/x for x in ('empty','base','result')]
            empty.write_bytes(struct.pack('<4sIII',b'ASHT',1,4,1))
            def layer(name, value):
                return SimpleNamespace(name=name, value=value)
            def encode(obj):
                return bytes([obj.value])*16, bytes([obj.value+1])*16, 0
            with patch.object(merge_pak,'_compress_layer',encode):
                merge_pak.merge_textures(empty,base,[layer('world',20),layer('iris',40),layer('skin',50)])
                merge_pak.merge_textures(base,result,[layer('skin',60),layer('new',80),layer('iris',90)])
            directory=merge_pak.read_texture_header(result)['entries']
            self.assertEqual([e['name'] for e in directory], ['world','iris','skin','new'])
            raw=result.read_bytes()
            for e,v in zip(directory,(20,90,60,80)):
                for off,block in [('ao',v),('no',v+1)]:
                    self.assertEqual(raw[e[off]:e[off]+16],bytes([block])*16)


if __name__=='__main__':unittest.main()
