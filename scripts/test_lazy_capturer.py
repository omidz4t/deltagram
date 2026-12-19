"""A voice call must not open the camera. Compiles the engine's camera switch."""
from pathlib import Path
import re
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
TGCALLS = ROOT / 'tdesktop/Telegram/ThirdParty/tgcalls/tgcalls'

PROGRAM = r'''
#include "DeltaLazyCapturer.h"

#include <cstdio>
#include <cstdlib>

std::string Log;

struct Fake {
	explicit Fake(std::string id) : id(std::move(id)) { Log += "+" + this->id; }
	~Fake() { Log += "-" + id; }
	std::string id;
};

using Camera = tgcalls::DeltaLazyCapturer<Fake>;

Camera Make() {
	return Camera(
		"a",
		[](const std::string &id) { return std::make_unique<Fake>(id); },
		[](Fake &fake) { Log += "!" + fake.id; });
}

void Check(const char *what, const std::string &expected) {
	if (Log != expected) {
		std::printf("%s: got '%s', expected '%s'\n", what, Log.c_str(), expected.c_str());
		std::exit(1);
	}
	Log.clear();
}

int main() {
	{
		auto camera = Make();
		camera.setEnabled(false);
		camera.setDevice("b");
	}
	Check("a voice call opens nothing, not even for another camera", "");
	{
		auto camera = Make();
		camera.setEnabled(true);
		Check("video on", "+a");
		camera.setEnabled(true);
		Check("video already on", "");
		camera.setDevice("b");
		Check("the old camera is closed before the new one opens", "!a-a+b");
		camera.setEnabled(false);
		Check("video off closes the camera", "!b-b");
		camera.setDevice("c");
		Check("another camera while video is off", "");
		camera.setEnabled(true);
		Check("video on again uses the chosen camera", "+c");
	}
	Check("the end of the call closes the camera", "!c-c");
}
'''


@unittest.skipUnless(shutil.which('c++'), 'A C++ compiler is required')
class LazyCapturerTests(unittest.TestCase):
    def test_camera_is_open_only_while_video_is_on(self):
        with tempfile.TemporaryDirectory() as folder:
            source = Path(folder) / 'test.cpp'
            source.write_text(PROGRAM)
            program = Path(folder) / 'test'
            subprocess.run(['c++', '-std=c++20', '-Wall', '-Wextra', '-Werror',
                            f'-I{TGCALLS}', str(source), '-o', str(program)], check=True)
            result = subprocess.run([str(program)], capture_output=True, text=True)
            self.assertEqual(result.returncode, 0, result.stdout)

    def test_engine_opens_cameras_only_through_the_switch(self):
        engine = (TGCALLS / 'DeltaCallEngine.cpp').read_text()
        self.assertEqual(engine.count('makeVideoCapturer('), 1)
        self.assertNotIn('VideoCaptureInterfaceObject', engine)
        self.assertNotIn('VideoCaptureInterface::Create', engine)
        # The switch follows the user's choice, at the start and later.
        self.assertEqual(re.findall(r'camera->setEnabled\((.*?)\)', engine),
                         ['videoEnabled', 'enabled'])
        self.assertIn(', videoEnabled(config.startWithVideo)', engine)

    def test_calls_use_the_current_video_choice(self):
        calls = (ROOT / 'tdesktop/Telegram/SourceFiles/delta/delta_calls.cpp').read_text()
        self.assertIn('cfg.startWithVideo = _active->withVideo;', calls)
        invitation = calls[calls.index('u"place_outgoing_call"_q'):]
        self.assertIn('_active->withVideo }', invitation[:invitation.index('](')])


if __name__ == '__main__':
    unittest.main()
