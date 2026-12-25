"""验证 GUI 队列取消后不会执行模型操作。"""

import asyncio
from pathlib import Path
import sys
from types import ModuleType, SimpleNamespace
import unittest

sys.path.insert(0, str(Path(sys.argv.pop(1)).resolve()))
precess = ModuleType("precess")
precess.app = SimpleNamespace()
sys.modules["precess"] = precess

from zenithgrid_mcp.host.gui_dispatch import GuiRequests, ToolRejected


class GuiDispatchTest(unittest.IsolatedAsyncioTestCase):
    def setUp(self):
        self.callbacks = {}
        precess.app.call_later = self.schedule
        precess.app.cancel_call = self.callbacks.pop
        self.requests = GuiRequests()
        self.requests.start()
        self.addCleanup(self.requests.close)

    def schedule(self, delay, callback):
        self.delay = delay
        self.callbacks[1] = callback
        return 1

    async def test_idle_backoff_and_batch_dispatch(self):
        self.assertEqual(self.delay, 20)
        for delay in (40, 80, 160, 200, 200):
            self.callbacks.pop(1)()
            self.assertEqual(self.delay, delay)

        executed = []
        tasks = [asyncio.create_task(self.requests.submit(executed.append, i)) for i in range(3)]
        await asyncio.sleep(0)
        self.callbacks.pop(1)()
        self.assertEqual(executed, [0, 1, 2])
        self.assertEqual(self.delay, 20)
        await asyncio.gather(*tasks)

    async def test_cancelled_request_is_not_executed(self):
        executed = []
        task = asyncio.create_task(self.requests.submit(executed.append, "write"))
        await asyncio.sleep(0)
        task.cancel()
        with self.assertRaises(asyncio.CancelledError):
            await task
        self.callbacks.pop(1)()
        self.assertEqual(executed, [])

    async def test_shutdown_rejects_new_work_and_cancels_pending_work(self):
        executed = []
        task = asyncio.create_task(self.requests.submit(executed.append, "write"))
        await asyncio.sleep(0)
        self.requests.close()
        with self.assertRaises(asyncio.CancelledError):
            await task
        with self.assertRaises(ToolRejected):
            await self.requests.submit(executed.append, "write")
        self.assertEqual(self.callbacks, {})
        self.assertEqual(executed, [])


if __name__ == "__main__":
    unittest.main()
