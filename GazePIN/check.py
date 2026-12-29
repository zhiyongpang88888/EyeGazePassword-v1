import horizontal_v2 as g
for direction in (-1,1):
    centers=[direction*.04,0,-direction*.04]
    for digit in range(1,10):
        picks=[]
        for slot in divmod(digit-1,3):
            focus=g.Focus(0)
            for i in range(70):
                choice=focus.update(i/30,None if i==39 else centers[slot],centers)
                if choice is not None:
                    picks.append(choice)
                    break
        assert g.digit(*picks)==digit
with g.mp.solutions.face_mesh.FaceMesh(max_num_faces=1,refine_landmarks=True) as mesh:
    assert g.feature(g.np.zeros((480,640,3),g.np.uint8),mesh) is None
print("Model and simulated selections OK")
