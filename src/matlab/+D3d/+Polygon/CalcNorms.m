% Copyright (c) 2014-2026, Andrew Cohen, Eric Wait, and Mark Winter
% All rights reserved.
%
% Redistribution and use in source and binary forms, with or without
% modification, are permitted under the terms of the BSD 3-Clause License.
% See the LICENSE file in the project root for full license text.

function [vertNormals, faceNormals] = CalcNorms(vertList, faceList)
    vertNormals = zeros(size(vertList,1),3);
    faceNormals = zeros(size(faceList,1),3);
    for i=1:size(faceList,1)
        face = faceList(i,:);
        edges = [vertList(face(2),:)-vertList(face(1),:);
                 vertList(face(3),:)-vertList(face(1),:);
                 vertList(face(3),:)-vertList(face(2),:)];
        
        edgeLen = sqrt(sum(edges.^2,2));
        edges = edges ./ repmat(edgeLen,1,3);
        
        faceDir = [dot(edges(1,:),edges(2,:));
                   dot(edges(3,:),-edges(1,:));
                   dot(edges(2,:),edges(3,:))];
        
        faceAngles = acos(faceDir);
        
        faceVec = cross(edges(1,:), edges(2,:));
        faceNormals(i,:) = faceVec / norm(faceVec);
        
        for k=1:3
            vertNormals(face(k),:) = vertNormals(face(k),:) + faceAngles(k)*faceNormals(i,:);
        end
    end
    vertLengths = sqrt(sum(vertNormals.^2,2));
    vertNormals = -(vertNormals ./ repmat(vertLengths,1,3));
end