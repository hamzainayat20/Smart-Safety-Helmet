import 'package:flutter/material.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:smart_safety/application/app_dependencies.dart';
import 'package:smart_safety/application/dashboard_view_model.dart';
import 'package:smart_safety/application/gps_map_view_model.dart';
import 'package:smart_safety/data/firebase_realtime_repositories.dart';
import 'package:smart_safety/data/mock_repositories.dart';
import 'package:smart_safety/domain/models.dart';
import 'package:smart_safety/domain/repositories.dart';
import 'package:smart_safety/presentation/formatters.dart';
import 'package:smart_safety/presentation/helmet_history.dart';
import 'package:smart_safety/presentation/live_sensor_diagnostics.dart';

final _now = DateTime.utc(2026, 12, 23, 13);

/// A stored schema 2.0 record. LoRa readings carry no instantaneous motion.
SensorReading _reading({
  Object? transport,
  Duration delay = const Duration(seconds: 2),
  Duration receivedAgo = const Duration(seconds: 1),
  double temperatureC = 22.8,
  Duration? gpsAge,
}) {
  final received = _now.subtract(receivedAgo);
  return parseCurrentReadingRecord({
    'schemaVersion': '2.0',
    'eventId': 'H-03_lora_f3e10c9f_7',
    'helmetId': 'H-03',
    'deviceTimestamp': received.subtract(delay).millisecondsSinceEpoch,
    'serverReceivedAt': received.millisecondsSinceEpoch,
    'firmwareVersion': '0.3.0-staging',
    'temperatureC': temperatureC,
    'humidityPct': 65.3,
    'mq7Raw': 1423,
    'mq7WarmUp': false,
    'mq135Raw': 117,
    'mq135WarmUp': false,
    'transport': ?transport,
    // As the backend stores helmet GPS: no HDOP and always "last known".
    if (gpsAge != null)
      'location': <Object?, Object?>{
        'latitude': 31.4,
        'longitude': 74.2,
        'capturedAt': _now.subtract(gpsAge).millisecondsSinceEpoch,
        'isLastKnown': true,
      },
    'sensorFaults': <Object?>[
      'batteryUnavailable',
      if (gpsAge == null) 'gpsUnavailable',
    ],
    'connectivity': 'online',
    'severity': 'unassessed',
  }, 'H-03')!;
}

/// A phone that last shared its position [age] ago.
final class _PhoneLocations implements WorkerLocationRepository {
  const _PhoneLocations(this.age);

  final Duration age;

  @override
  Stream<Map<String, WorkerLocation>> watchLatestLocations(UserProfile actor) =>
      Stream.value({
        'H-03': WorkerLocation(
          latitudeDegrees: 31.5,
          longitudeDegrees: 74.3,
          accuracyM: 8,
          updatedAt: _now.subtract(age),
          source: 'phoneGps',
        ),
      });

  @override
  Future<void> writeLocation({
    required UserProfile actor,
    required Helmet helmet,
    required double latitudeDegrees,
    required double longitudeDegrees,
    required double accuracyM,
  }) => throw UnsupportedError('Not used by these tests');
}

/// The map's view of helmet H-03 for one reading and one phone.
Future<HelmetMapItem> _mapItem(
  SensorReading reading, {
  WorkerLocationRepository phone = const NoopWorkerLocationRepository(),
}) async {
  final data = MockDataSet.currentDemo(referenceTimeUtc: _now);
  data.readings['H-03'] = reading;
  final authentication = MockAuthenticationRepository(data);
  final users = MockUserRepository(data);
  final dashboard = DashboardViewModel(
    profile: data.users['supervisor-demo']!,
    dependencies: AppDependencies(
      authentication: authentication,
      users: users,
      sites: MockSiteRepository(data),
      helmets: MockHelmetRepository(data),
      readings: MockReadingRepository(data),
      workerLocations: phone,
      alerts: MockAlertRepository(data),
      configuration: MockConfigurationRepository(data),
      dataSourceKind: DataSourceKind.deterministicMock,
    ),
    clock: () => _now,
    freshnessTick: const Duration(hours: 1),
  )..start();
  await Future<void>.delayed(const Duration(milliseconds: 10));
  final map = GpsMapViewModel(dashboard: dashboard, clock: () => _now);
  final item = map.itemForHelmet('H-03')!;
  map.dispose();
  dashboard.dispose();
  authentication.dispose();
  users.dispose();
  return item;
}

SafetyAlert _alert(Duration delay) => SafetyAlert(
  alertId: 'alert-1',
  eventId: 'event-1',
  helmetId: 'H-03',
  siteId: 'site-main',
  type: AlertType.fall,
  severity: SafetySeverity.critical,
  evidence: const {'fallProbability': 0.9},
  deviceTimestamp: _now.subtract(delay),
  serverReceivedAt: _now,
  status: AlertStatus.created,
);

void main() {
  test('a fresh helmet GPS position is not shown as lost', () async {
    final fresh = await _mapItem(_reading(gpsAge: const Duration(seconds: 5)));
    expect(fresh.location!.latitudeDegrees, 31.4);
    // The marker follows the sensors (gas is warming up in this record).
    expect(fresh.markerState, HelmetMapState.warning);

    final old = await _mapItem(_reading(gpsAge: const Duration(minutes: 3)));
    expect(old.markerState, HelmetMapState.stale);

    final none = await _mapItem(_reading());
    expect(none.location, isNull);
    expect(none.markerState, HelmetMapState.gpsLost);
  });

  test('helmet GPS replaces the phone only when the phone is old', () async {
    final reading = _reading(gpsAge: const Duration(seconds: 5));

    final livePhone = await _mapItem(
      reading,
      phone: const _PhoneLocations(Duration(seconds: 30)),
    );
    expect(livePhone.isPhoneLocation, isTrue);
    expect(livePhone.location!.latitudeDegrees, 31.5);

    final oldPhone = await _mapItem(
      reading,
      phone: const _PhoneLocations(Duration(minutes: 10)),
    );
    expect(oldPhone.isPhoneLocation, isFalse);
    expect(oldPhone.location!.latitudeDegrees, 31.4);

    // Both old: the newer of the two is kept.
    final bothOld = await _mapItem(
      _reading(gpsAge: const Duration(minutes: 20)),
      phone: const _PhoneLocations(Duration(minutes: 10)),
    );
    expect(bothOld.isPhoneLocation, isTrue);

    final noHelmetGps = await _mapItem(
      _reading(),
      phone: const _PhoneLocations(Duration(minutes: 10)),
    );
    expect(noHelmetGps.isPhoneLocation, isTrue);
  });

  test('trends follow measured time when queued readings arrive late', () {
    final first = _reading(
      temperatureC: 20,
      delay: const Duration(minutes: 5),
      receivedAgo: const Duration(seconds: 1),
    );
    final second = _reading(
      temperatureC: 25,
      receivedAgo: const Duration(minutes: 1),
    );
    final third = _reading(
      temperatureC: 30,
      receivedAgo: const Duration(seconds: 10),
    );
    expect(trendSeries([third, first, second], (r) => r.temperatureC), [
      20,
      25,
      30,
    ]);
  });

  test('a late alert says when it really happened', () {
    expect(alertDelayLabel(_alert(const Duration(seconds: 3))), isNull);
    expect(
      alertDelayLabel(_alert(const Duration(seconds: 40))),
      'happened 40 s earlier',
    );
    expect(
      alertDelayLabel(_alert(const Duration(minutes: 5))),
      'happened 5 min earlier',
    );
  });

  test('transport is read, and unknown values never break the reading', () {
    expect(_reading(transport: 'lora').transport, ReadingTransport.lora);
    expect(_reading(transport: 'wifi').transport, ReadingTransport.wifi);
    // The firmware marks only LoRa readings.
    expect(_reading().transport, ReadingTransport.wifi);
    expect(_reading(transport: 'satellite').transport, isNull);
    expect(_reading(transport: 'lora').toJson()['transport'], 'lora');
  });

  test('labels say how a reading arrived and how late it was', () {
    expect(readingTransportLabel(_reading(transport: 'lora')), 'LoRa backup');
    expect(readingTransportLabel(_reading()), 'Wi-Fi');
    expect(readingTransportLabel(null), isNull);
    expect(
      readingDelayLabel(_reading(delay: const Duration(seconds: 15))),
      isNull,
    );
    expect(
      readingDelayLabel(_reading(delay: const Duration(seconds: 40))),
      'Delayed 40 s',
    );
    expect(
      readingDelayLabel(_reading(delay: const Duration(minutes: 5))),
      'Delayed 5 min',
    );
    // A helmet clock running ahead is not a delay and not "newer".
    final ahead = _reading(delay: const Duration(seconds: -20));
    expect(readingDelayLabel(ahead), isNull);
    expect(ahead.measuredAt, ahead.serverReceivedAt);
  });

  test('a queued reading that has only just arrived is stale', () async {
    Future<(MonitoringState, DateTime?)> stateOf(SensorReading reading) async {
      final data = MockDataSet.currentDemo(referenceTimeUtc: _now);
      data.readings['H-03'] = reading;
      final authentication = MockAuthenticationRepository(data);
      final users = MockUserRepository(data);
      final viewModel = DashboardViewModel(
        profile: data.users['supervisor-demo']!,
        dependencies: AppDependencies(
          authentication: authentication,
          users: users,
          sites: MockSiteRepository(data),
          helmets: MockHelmetRepository(data),
          readings: MockReadingRepository(data),
          assessments: MockAssessmentRepository(data),
          alerts: MockAlertRepository(data),
          configuration: MockConfigurationRepository(data),
          dataSourceKind: DataSourceKind.deterministicMock,
        ),
        clock: () => _now,
        freshnessTick: const Duration(hours: 1),
      )..start();
      await Future<void>.delayed(const Duration(milliseconds: 10));
      final helmet = data.helmets['H-03']!;
      final result = (
        viewModel.monitoringStateFor(helmet),
        viewModel.lastUpdateFor(helmet),
      );
      viewModel.dispose();
      authentication.dispose();
      users.dispose();
      return result;
    }

    final live = await stateOf(_reading(transport: 'lora'));
    expect(live.$1, MonitoringState.warmingUp);

    final queued = await stateOf(
      _reading(transport: 'lora', delay: const Duration(minutes: 5)),
    );
    expect(queued.$1, MonitoringState.stale);
    expect(queued.$2, _now.subtract(const Duration(minutes: 5, seconds: 1)));
  });

  testWidgets('diagnostics show LoRa backup, delay and raw gas', (
    tester,
  ) async {
    await tester.pumpWidget(
      MaterialApp(
        home: Scaffold(
          body: SingleChildScrollView(
            child: LiveSensorDiagnostics(
              reading: _reading(
                transport: 'lora',
                delay: const Duration(minutes: 5),
              ),
              isLive: false,
              nowUtc: _now,
            ),
          ),
        ),
      ),
    );
    expect(find.text('LoRa backup · Delayed 5 min'), findsOneWidget);
    expect(find.text('Stale · last updated 5m ago'), findsWidgets);
    expect(find.text('1423 (Raw ADC — not ppm)'), findsOneWidget);
    expect(find.text('117 (Raw ADC — not ppm)'), findsOneWidget);
  });
}
