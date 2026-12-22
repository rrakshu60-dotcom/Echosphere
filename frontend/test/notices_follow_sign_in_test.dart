import 'dart:async';
import 'dart:convert';
import 'dart:io';

import 'package:flutter_test/flutter_test.dart';
import 'package:get/get.dart';
import 'package:shared_preferences/shared_preferences.dart';
import 'package:echosphere/controllers/announcement_controller.dart';
import 'package:echosphere/controllers/auth_controller.dart';
import 'package:echosphere/services/echosphere_api_service.dart';

Map<String, dynamic> _notice(int id, String status) => {
      'id': id,
      'title': 'Notice $id',
      'description': 'Text',
      'status': status,
      'priority': 'NORMAL',
      'target_audience': 'Entire College',
      'created_at': DateTime.now().toUtc().subtract(const Duration(days: 30)).toIso8601String(),
    };

/// Stands in for the backend: notices need a sign-in, and only staff get unpublished ones.
class _FakeBackend {
  late final HttpServer server;
  final List<String?> noticeRequests = [];
  bool failing = false;
  Completer<void>? holdNotices;
  int _session = 0;

  Future<void> start() async {
    server = await HttpServer.bind(InternetAddress.loopbackIPv4, 0);
    server.listen((req) async {
      final body = await utf8.decoder.bind(req).join();
      final auth = req.headers.value('authorization');
      final path = req.uri.path;
      if (path == '/auth/login') {
        final staff = body.contains('admin');
        final sid = ++_session;
        _reply(req, 200, {
          'access_token': staff ? 'admin-$sid' : 'student-$sid',
          'refresh_token': 'refresh-$sid',
          'session_id': sid,
          'user_id': staff ? 1 : 15,
          'full_name': staff ? 'Admin' : 'Student',
          'role': staff ? 'Dev Admin' : 'Student',
        });
      } else if (path == '/announcements/') {
        noticeRequests.add(auth);
        await holdNotices?.future;
        if (auth == null) return _reply(req, 401, {'detail': 'Not authenticated'});
        if (failing) return _reply(req, 500, {'detail': 'Server error'});
        _reply(req, 200, [
          _notice(1, 'PUBLISHED'),
          _notice(2, 'PUBLISHED'),
          if (auth.contains('admin')) _notice(3, 'DRAFT'),
        ]);
      } else if (path == '/announcements/approval-queue') {
        _reply(req, 200, []);
      } else {
        _reply(req, 200, {});
      }
    });
  }

  void _reply(HttpRequest req, int status, Object body) {
    req.response
      ..statusCode = status
      ..headers.contentType = ContentType.json
      ..write(jsonEncode(body))
      ..close();
  }
}

Future<void> _until(bool Function() done) async {
  for (var i = 0; i < 200 && !done(); i++) {
    await Future<void>.delayed(const Duration(milliseconds: 20));
  }
  expect(done(), isTrue, reason: 'timed out');
}

Future<void> _settle() => Future<void>.delayed(const Duration(milliseconds: 300));

void main() {
  late _FakeBackend backend;
  late AuthController auth;
  late AnnouncementController notices;

  List<int> ids() => notices.allAnnouncements.map((a) => a.id).toList()..sort();
  Future<bool> signIn(String who) => auth.login(identifier: who, password: 'x');

  setUp(() async {
    Get.testMode = false;
    SharedPreferences.setMockInitialValues({});
    backend = _FakeBackend();
    await backend.start();
    final api = EchosphereApiService();
    await api.sessions.clear();
    api.setAuthToken(null);
    api.setBaseUrl('http://127.0.0.1:${backend.server.port}');
    auth = Get.put(AuthController());
    notices = Get.put(AnnouncementController());
    await auth.sessionRestored;
    await _settle();
  });

  tearDown(() async {
    Get.reset();
    await backend.server.close(force: true);
  });

  // Signs out without the page change, which needs a running app
  void signOut() {
    EchosphereApiService().setAuthToken(null);
    auth.token.value = '';
    auth.currentUser.value = null;
    auth.isLoggedIn.value = false;
  }

  test('notices load as soon as a student signs in', () async {
    expect(backend.noticeRequests, isEmpty, reason: 'nothing to ask for before sign-in');
    expect(await signIn('student'), isTrue);
    await _until(() => notices.allAnnouncements.isNotEmpty);
    expect(ids(), [1, 2]);
  });

  test("the next user never sees the previous user's notices", () async {
    await signIn('admin');
    await _until(() => notices.allAnnouncements.isNotEmpty);
    expect(ids(), [1, 2, 3]);

    signOut();
    expect(ids(), isEmpty);

    await signIn('student');
    await _until(() => notices.allAnnouncements.isNotEmpty);
    expect(ids(), [1, 2]);
  });

  test("a late reply to the previous user's request is ignored", () async {
    backend.holdNotices = Completer<void>();
    await signIn('admin');
    await _until(() => backend.noticeRequests.length == 1);
    signOut();
    await signIn('student');
    await _until(() => backend.noticeRequests.length == 2);
    backend.holdNotices!.complete();
    await _until(() => notices.allAnnouncements.isNotEmpty);
    await _settle();
    expect(ids(), [1, 2]);
  });

  test('a failed refresh keeps the notices already shown', () async {
    await signIn('student');
    await _until(() => notices.allAnnouncements.isNotEmpty);
    backend.failing = true;
    await notices.fetchAnnouncements();
    expect(ids(), [1, 2]);
    expect(notices.isLoading.value, isFalse);
  });
}
