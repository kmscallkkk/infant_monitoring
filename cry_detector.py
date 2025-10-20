#!/usr/bin/env python3
# -*- coding: utf-8 -*-

import pyaudio
import numpy as np
import tensorflow as tf
import librosa
import time
import socket
import struct
import logging
import signal
import sys
from collections import deque
from threading import Thread, Event

# 로깅 설정
logging.basicConfig(
    level=logging.INFO,
    format='[%(asctime)s] [%(levelname)s] %(message)s',
    datefmt='%Y-%m-%d %H:%M:%S'
)
logger = logging.getLogger(__name__)

class CryDetector:
    def __init__(self, config_file='config.txt'):
        # 설정 로드
        self.config = self.load_config(config_file)
        
        # 오디오 설정
        self.CHUNK = 44100 * 2  # 2초
        self.FORMAT = pyaudio.paFloat32
        self.CHANNELS = 1
        self.RATE = 44100
        self.THRESHOLD = 0.9
        self.n_mels = 128
        
        # 연속 감지 설정
        self.detection_window = 5  # 5초
        self.detection_threshold = 2  # 5초 내 2번
        self.detections = deque(maxlen=10)
        
        # 종료 이벤트
        self.shutdown_event = Event()
        
        # 소켓
        self.sock = None
        self.connected = False
        
        # PyAudio
        self.p = None
        self.stream = None
        
        # 모델
        self.model = None
        
    def load_config(self, filename):
        """설정 파일 로드"""
        config = {
            'server_host': 'localhost',
            'server_port': 8080,
            'model_path': 'baby_cry_model.keras'
        }
        
        try:
            with open(filename, 'r') as f:
                for line in f:
                    if '=' in line:
                        key, value = line.strip().split('=', 1)
                        config[key] = value
            logger.info(f"Configuration loaded from {filename}")
        except FileNotFoundError:
            logger.warning(f"Configuration file not found, using defaults")
        
        return config
    
    def connect_to_server(self):
        """서버 연결"""
        max_retries = 10
        retry_delay = 1
        
        for attempt in range(max_retries):
            try:
                self.sock = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
                self.sock.connect((
                    self.config['server_host'],
                    int(self.config['server_port'])
                ))
                self.connected = True
                logger.info("Connected to server")
                return True
                
            except Exception as e:
                logger.warning(f"Connection attempt {attempt + 1}/{max_retries} failed: {e}")
                if self.sock:
                    self.sock.close()
                    self.sock = None
                
                if attempt < max_retries - 1:
                    time.sleep(retry_delay)
                    retry_delay = min(retry_delay * 2, 30)
        
        logger.error("Failed to connect to server")
        return False
    
    def send_signal(self, state):
        """서버에 상태 전송"""
        if not self.connected or not self.sock:
            return False
        
        try:
            data = struct.pack('i', state)
            self.sock.send(data)
            return True
        except Exception as e:
            logger.error(f"Failed to send signal: {e}")
            self.connected = False
            return False
    
    def load_model(self):
        """딥러닝 모델 로드"""
        try:
            logger.info("Loading model...")
            self.model = tf.keras.models.load_model(self.config['model_path'])
            logger.info("Model loaded successfully")
            return True
        except Exception as e:
            logger.error(f"Failed to load model: {e}")
            return False
    
    def init_audio(self):
        """오디오 초기화"""
        try:
            self.p = pyaudio.PyAudio()
            self.stream = self.p.open(
                format=self.FORMAT,
                channels=self.CHANNELS,
                rate=self.RATE,
                input=True,
                frames_per_buffer=self.CHUNK,
                stream_callback=None
            )
            logger.info("Audio initialized")
            return True
        except Exception as e:
            logger.error(f"Failed to initialize audio: {e}")
            return False
    
    def process_audio(self, audio_data):
        """오디오 전처리"""
        try:
            # 멜 스펙트로그램 변환
            mel_spec = librosa.feature.melspectrogram(
                y=audio_data,
                sr=self.RATE,
                n_mels=self.n_mels,
                n_fft=2048,
                hop_length=512
            )
            mel_spec_db = librosa.power_to_db(mel_spec, ref=np.max)
            
            # 크기 맞추기
            if mel_spec_db.shape[1] < 173:
                pad_width = 173 - mel_spec_db.shape[1]
                mel_spec_db = np.pad(mel_spec_db, ((0, 0), (0, pad_width)))
            else:
                mel_spec_db = mel_spec_db[:, :173]
            
            # 배치 차원 추가
            mel_spec_db = np.expand_dims(mel_spec_db, axis=-1)
            mel_spec_db = np.expand_dims(mel_spec_db, axis=0)
            
            return mel_spec_db
            
        except Exception as e:
            logger.error(f"Audio processing error: {e}")
            return None
    
    def detect(self):
        """메인 감지 루프"""
        logger.info("Cry detection started")
        logger.info("Press Ctrl+C to stop")
        
        # 초기 상태 전송
        self.send_signal(0)
        
        error_count = 0
        max_errors = 10
        
        while not self.shutdown_event.is_set():
            try:
                # 오디오 읽기
                audio_data = np.frombuffer(
                    self.stream.read(self.CHUNK, exception_on_overflow=False),
                    dtype=np.float32
                )
                
                # 소리 크기 체크
                if np.abs(audio_data).mean() < 0.01:
                    time.sleep(0.1)
                    continue
                
                # 전처리
                mel_spec = self.process_audio(audio_data)
                if mel_spec is None:
                    continue
                
                # 예측
                prediction = self.model.predict(mel_spec, verbose=0)
                prob = prediction[0][0]
                
                current_time = time.time()
                
                # 울음 감지
                if prob > self.THRESHOLD:
                    # 오래된 감지 제거
                    self.detections = deque([
                        t for t in self.detections 
                        if current_time - t < self.detection_window
                    ], maxlen=10)
                    
                    self.detections.append(current_time)
                    
                    # 임계값 확인
                    if len(self.detections) >= self.detection_threshold:
                        logger.info(f"Baby crying detected! (confidence: {prob:.2%})")
                        self.send_signal(2)
                        
                        # 중복 알림 방지
                        time.sleep(2)
                        self.detections.clear()
                else:
                    self.send_signal(0)
                
                # 에러 카운터 리셋
                error_count = 0
                time.sleep(0.1)
                
            except IOError as e:
                logger.warning(f"Audio read error: {e}")
                error_count += 1
                if error_count > max_errors:
                    logger.error("Too many audio errors, stopping")
                    break
                time.sleep(0.1)
                
            except Exception as e:
                logger.error(f"Unexpected error: {e}")
                error_count += 1
                if error_count > max_errors:
                    break
                time.sleep(0.5)
        
        logger.info("Cry detection stopped")
    
    def cleanup(self):
        """리소스 정리"""
        logger.info("Cleaning up...")
        
        if self.stream:
            self.stream.stop_stream()
            self.stream.close()
        
        if self.p:
            self.p.terminate()
        
        if self.sock:
            self.sock.close()
        
        logger.info("Cleanup complete")
    
    def run(self):
        """메인 실행"""
        # 시그널 핸들러
        def signal_handler(sig, frame):
            logger.info("Shutdown signal received")
            self.shutdown_event.set()
        
        signal.signal(signal.SIGINT, signal_handler)
        signal.signal(signal.SIGTERM, signal_handler)
        
        # 초기화
        if not self.connect_to_server():
            return 1
        
        if not self.load_model():
            return 1
        
        if not self.init_audio():
            return 1
        
        # 감지 시작
        try:
            self.detect()
        finally:
            self.cleanup()
        
        return 0

if __name__ == "__main__":
    detector = CryDetector()
    sys.exit(detector.run())